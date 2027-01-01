// File: src/query/lexer.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "lexer.hpp"
#include "names.hpp"

#include <charconv>
#include <chrono>
#include <cmath>
#include <limits>


namespace logweaver::impl::query {

    namespace {

        using enum TokenKind;
        using Code = SyntaxCode;
        using View = std::string_view;
        constexpr auto magnitude = std::uint64_t{1} << 63;

        int hex(char c)
        {
            if (digit(c)) return c - '0';
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            return -1;
        }

        bool scalar(unsigned v)
        {
            return v <= 0x10ffff && !(v >= 0xd800 && v <= 0xdfff);
        }

        void encode(std::string& out, unsigned v)
        {
            if (v <= 127) {
                out += static_cast<char>(v);
                return;
            }
            const int count = v < 0x800 ? 1 : v < 0x10000 ? 2 : 3;
            const auto prefix = count == 1 ? 0xc0 : count == 2 ? 0xe0 : 0xf0;
            out += static_cast<char>(prefix | (v >> (count * 6)));
            for (int i = count - 1; i >= 0; --i)
                out += static_cast<char>(0x80 | ((v >> (i * 6)) & 63));
        }

        class Lexer {
        public:
            explicit Lexer(View input) : input_(input) {}
            std::vector<Token> scan();

        private:
            View input_;
            std::size_t pos_{}, line_{1}, column_{1};
            Token current_;

            char peek(std::size_t i = 0) const { return pos_ + i < input_.size() ? input_[pos_ + i] : '\0'; }
            bool at(View s) const { return input_.substr(pos_).starts_with(s); }
            void advance();
            bool take(char c)
            {
                if (peek() != c) return false;
                advance();
                return true;
            }
            [[noreturn]] void fail(const char* message, Code code = Code::invalid_literal) const
            {
                auto span = current_.span;
                span.end = pos_ == span.begin && pos_ < input_.size() ? pos_ + 1 : pos_;
                throw SyntaxError(code, span, message);
            }
            Value quoted(char prefix);
            Value temporal();
            unsigned decimal(unsigned width);
            std::string digits(int base);
            std::uint64_t integer(View s, int base);
            Value number();
            Value duration(std::string whole, std::string fraction);
            std::int64_t signed_value(std::uint64_t n);
        };

        void Lexer::advance()
        {
            const auto begin = pos_;
            const auto c = static_cast<unsigned char>(input_[pos_++]);
            if (c >= 128) {
                const auto bad = [&] {
                    throw SyntaxError(Code::lexical, {begin, pos_, line_, column_}, "Invalid UTF-8");
                };
                if (c < 0xc2 || c > 0xf4) bad();
                const int count = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
                unsigned v = c & (0x3f >> count);
                for (int i = 0; i < count; ++i) {
                    if ((peek() & 0xc0) != 0x80) bad();
                    v = (v << 6) | (input_[pos_++] & 63);
                }
                if (!scalar(v) || (count == 2 && v < 0x800) || (count == 3 && v < 0x10000)) bad();
            }
            if (c == '\n') {
                ++line_;
                column_ = 1;
            } else {
                ++column_;
            }
        }

        Value Lexer::quoted(char prefix)
        {
            advance(); // Opening quote
            std::string text;
            for (;;) {
                if (pos_ == input_.size()) fail("Unterminated literal");
                if (take('\'')) {
                    if (!take('\'')) break;
                    text += '\'';
                } else if (prefix == 'e' && take('\\')) {
                    const auto escape = peek();
                    if (!escape) fail("Incomplete escape");
                    advance();
                    switch (escape) {
                    case 'n': text += '\n'; break;
                    case 'r': text += '\r'; break;
                    case 't': text += '\t'; break;
                    case '\\': case '\'': text += escape; break;
                    case 'u': case 'U': {
                        unsigned v{};
                        for (int i = 0; i < (escape == 'u' ? 4 : 8); ++i) {
                            if (hex(peek()) < 0) fail("Expected Unicode escape digits");
                            v = v * 16 + hex(peek());
                            advance();
                        }
                        if (!scalar(v)) fail("Invalid Unicode scalar");
                        encode(text, v);
                        break;
                    }
                    default: fail("Unknown escape");
                    }
                } else {
                    const auto start = pos_;
                    advance();
                    text += input_.substr(start, pos_ - start);
                }
            }
            if (prefix == 'x') {
                if (text.size() % 2) fail("Incomplete binary byte");
                Binary bytes;
                for (std::size_t i = 0; i < text.size(); i += 2) {
                    const auto a = hex(text[i]), b = hex(text[i + 1]);
                    if (a < 0 || b < 0) fail("Invalid binary digit");
                    bytes.push_back(static_cast<std::byte>(16 * a + b));
                }
                return bytes;
            }
            if (prefix == 'u') {
                if (text.size() != 36) fail("Expected UUID in 8-4-4-4-12 form");
                Uuid id;
                for (int i = 0; i < 36; ++i) {
                    if (i == 8 || i == 13 || i == 18 || i == 23) {
                        if (text[i] != '-') fail("Expected UUID separator");
                    } else {
                        if (hex(text[i]) < 0) fail("Expected UUID hex digit");
                        auto& half = i < 18 ? id.high : id.low;
                        half = (half << 4) | hex(text[i]);
                    }
                }
                return id;
            }
            return text;
        }

        unsigned Lexer::decimal(unsigned width)
        {
            unsigned v{};
            while (width--) {
                if (!digit(peek())) fail("Expected temporal digits");
                v = v * 10 + (peek() - '0');
                advance();
            }
            return v;
        }

        Value Lexer::temporal()
        {
            using namespace std::chrono;
            const bool date = peek(2) != ':';
            Date d{};
            if (date) {
                d.year = static_cast<int>(decimal(4));
                if (!take('-')) fail("Expected date separator");
                d.month = decimal(2);
                if (!take('-')) fail("Expected date separator");
                d.day = decimal(2);
                if (!year_month_day{year{d.year}, month{d.month}, day{d.day}}.ok()) fail("Invalid Gregorian date");
                if (!take('T') && !take('t')) return d;
            }
            const auto h = decimal(2);
            if (!take(':')) fail("Expected time separator");
            const auto m = decimal(2);
            unsigned s{}, fraction{};
            if (take(':')) {
                s = decimal(2);
                if (peek() == '.' && digit(peek(1))) {
                    advance();
                    for (int i = 0; i < 9; ++i)
                        fraction = fraction * 10 + (digit(peek()) ? decimal(1) : 0);
                    if (digit(peek())) fail("Too many fractional digits");
                }
            }
            const auto time = TimeOfDay::hms(h, m, s, fraction);
            if (time.ns < 0) fail("Invalid time of day");
            if (!date) return time;
            LocalDateTime result{d,time};
            if (take('Z') || take('z')) {
                result.offset_minutes = 0;
            } else if ((peek() == '+' || peek() == '-') && peek(3) == ':') {
                const int sign = peek() == '-' ? -1 : 1;
                advance();
                const auto hours = decimal(2);
                advance();
                const auto minutes = decimal(2);
                if (hours > 23 || minutes > 59) fail("Invalid UTC offset");
                result.offset_minutes = sign * static_cast<int>(hours * 60 + minutes);
            }
            return result;
        }

        std::string Lexer::digits(int base)
        {
            std::string result;
            while (hex(peek()) >= 0 && hex(peek()) < base) {
                result += peek();
                advance();
                if (take('_') && (hex(peek()) < 0 || hex(peek()) >= base))
                    fail("Expected digit after separator");
            }
            if (result.empty()) fail("Expected digits");
            return result;
        }

        std::uint64_t Lexer::integer(View s, int base)
        {
            std::uint64_t value{};
            if (std::from_chars(s.data(), s.data() + s.size(), value, base).ec != std::errc{} || value > magnitude)
                fail("Integer out of range");
            return value;
        }

        std::int64_t Lexer::signed_value(std::uint64_t n)
        {
            current_.requires_minus = n == magnitude;
            return current_.requires_minus ? std::numeric_limits<std::int64_t>::min() : static_cast<std::int64_t>(n);
        }

        Value Lexer::duration(std::string whole, std::string fraction)
        {
            struct Unit { View name; std::uint64_t ns; };
            static constexpr Unit units[] = {
                {"ns",1}, {"us",1000}, {"ms",1'000'000}, {"s",1'000'000'000},
                {"m",60'000'000'000}, {"h",3'600'000'000'000}, {"d",86'400'000'000'000},
                {"w",604'800'000'000'000}
            };
            std::uint64_t total{}, previous = magnitude;
            for (;;) {
                const auto start = pos_;
                while (identifier_start(peek())) advance();
                const auto name = folded(input_.substr(start, pos_ - start));
                std::uint64_t unit{};
                for (const auto& u : units)
                    if (name == u.name) unit = u.ns;
                if (!unit || unit >= previous) fail("Expected a smaller duration unit");
                previous = unit;
                const auto count = integer(whole, 10);
                if (count > (magnitude - total) / unit) fail("Duration out of range");
                total += count * unit;
                if (!fraction.empty()) {
                    // Carry from the least significant decimal digit. A nonzero
                    // remainder here can never be cancelled by a higher digit.
                    std::uint64_t part{};
                    for (auto i = fraction.rbegin(); i != fraction.rend(); ++i) {
                        const auto scaled = (*i - '0') * unit + part;
                        if (scaled % 10) fail("Duration is not an integral nanosecond count");
                        part = scaled / 10;
                    }
                    if (part > magnitude - total) fail("Duration out of range");
                    total += part;
                    if (digit(peek())) fail("Only the last duration component may be fractional");
                }
                if (!digit(peek())) return Duration{signed_value(total)};
                whole = digits(10);
                if (take('.')) fraction = digits(10);
            }
        }

        Value Lexer::number()
        {
            if (at("0x") || at("0X") || at("0b") || at("0B")) {
                const int base = peek(1) == 'x' || peek(1) == 'X' ? 16 : 2;
                advance();
                advance();
                return signed_value(integer(digits(base), base));
            }
            auto whole = digits(10);
            std::string fraction;
            if (peek() == '.' && digit(peek(1))) {
                advance();
                fraction = digits(10);
            }
            const bool exponent = peek() == 'e' || peek() == 'E';
            if (!exponent && identifier_start(peek()))
                return duration(std::move(whole), std::move(fraction));
            if (!exponent && fraction.empty())
                return signed_value(integer(whole, 10));
            if (!fraction.empty()) whole += "." + fraction;
            if (exponent) {
                advance();
                whole += 'e';
                if (take('-')) whole += '-';
                else if (take('+')) whole += '+';
                whole += digits(10);
            }
            double value{};
            const auto last = whole.data() + whole.size();
            const auto result = std::from_chars(whole.data(), last, value);
            if (result.ec != std::errc{} || result.ptr != last || !std::isfinite(value))
                fail("Real literal out of range");
            return value;
        }

        std::vector<Token> Lexer::scan()
        {
            std::vector<Token> tokens;
            for (;;) {
                current_ = {};
                current_.span = {pos_, pos_, line_, column_};
                if (tokens.size() >= 32768) fail("Token limit exceeded", Code::complexity_limit);
                if (pos_ == input_.size()) {
                    current_.kind = end;
                    tokens.push_back(std::move(current_));
                    return tokens;
                }
                const char c = peek();
                if (View(" \t\r\n\f\v").find(c) != View::npos) {
                    advance();
                    continue;
                }
                if (at("--")) {
                    while (pos_ < input_.size() && peek() != '\n') advance();
                    continue;
                }
                if (at("/*")) {
                    advance();
                    advance();
                    while (!at("*/")) {
                        if (pos_ == input_.size()) fail("Unterminated comment", Code::lexical);
                        advance();
                    }
                    advance();
                    advance();
                    continue;
                }
                current_.kind = literal;
                if (c == '\'' || (peek(1) == '\'' && View("EeXxUu").find(c) != View::npos)) {
                    if (c != '\'') advance();
                    current_.value = quoted(folded(View(&c, 1))[0]);
                } else if (digit(c)) {
                    current_.value = number();
                    if (identifier_part(peek())) fail("Invalid numeric suffix");
                } else if (c == '@' && digit(peek(1))) {
                    advance();
                    current_.value = temporal();
                    if (identifier_part(peek()) || peek() == ':') fail("Invalid temporal suffix");
                } else if (c == '@' || c == '$' || identifier_start(c)) {
                    current_.kind = c == '@' ? constant : c == '$' ? variable : word;
                    if (c == '@' || c == '$') advance();
                    if (!identifier_start(peek())) fail("Expected identifier", Code::lexical);
                    while (identifier_part(peek())) advance();
                } else {
                    current_.kind = symbol;
                    if (at("<=") || at(">=") || at("<>") || at("!=") || at("<<") || at(">>") || at("||"))
                        advance();
                    else if (View("()[]{},.;+-*/%=<>|&^~").find(c) == View::npos || at("==")) {
                        advance();
                        fail("Unexpected character", Code::lexical);
                    }
                    advance();
                }
                auto& span = current_.span;
                span.end = pos_;
                current_.spelling = input_.substr(span.begin, pos_ - span.begin);
                tokens.push_back(std::move(current_));
            }
        }

    } // namespace

    std::vector<Token> lex(std::string_view source)
    {
        if (source.size() > 1'048'576)
            throw SyntaxError(SyntaxCode::complexity_limit, {0, source.size(), 1, 1}, "Source exceeds one MiB");
        return Lexer(source).scan();
    }

} // namespace logweaver::impl::query
