// File: src/query/sqlitefunctions.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "sqlitefunctions.hpp"
#include "calendar.hpp"

#include <sqlite3.h>

#include <array>
#include <cmath>
#include <string_view>
#include <type_traits>


namespace logweaver::impl::query {

    namespace {

        using Text = std::string_view;

        Text text(sqlite3_value* value)
        {
            const auto* data = reinterpret_cast<const char*>(sqlite3_value_text(value));
            if (!data)
                throw std::bad_alloc{};
            return {data, static_cast<std::size_t>(sqlite3_value_bytes(value))};
        }

        // A UTF-8 lead byte and its continuation bytes form one position.
        void advance(Text& s)
        {
            s.remove_prefix(1);
            while (!s.empty() && (static_cast<unsigned char>(s.front()) & 0xc0) == 0x80)
                s.remove_prefix(1);
        }

        Text character(Text s)
        {
            auto rest = s;
            advance(rest);
            return s.substr(0, s.size() - rest.size());
        }

        bool matches(Text input, Text pattern)
        {
            Text retry, suffix;
            bool wildcard{};
            while (!input.empty()) {
                if (pattern.starts_with('%')) {
                    pattern.remove_prefix(1);
                    wildcard = true;
                    retry = input;
                    suffix = pattern;
                } else if (!pattern.empty() && (pattern.front() == '_' || character(pattern) == character(input))) {
                    advance(pattern);
                    advance(input);
                } else if (wildcard && !retry.empty()) {
                    advance(retry);
                    input = retry;
                    pattern = suffix;
                } else {
                    return false;
                }
            }
            return pattern.find_first_not_of('%') == Text::npos;
        }

        void finite(sqlite3_context* ctx, double value)
        {
            if (std::isfinite(value))
                sqlite3_result_double(ctx, value);
        }

        template<auto function>
        void invoke(sqlite3_context* ctx, int argc, sqlite3_value** args) noexcept
        {
            // SQLite initializes the result to NULL.
            for (int i = 0; i < argc; ++i)
                if (sqlite3_value_type(args[i]) == SQLITE_NULL)
                    return;
            try {
                function(ctx, argc, args);
            } catch (const std::bad_alloc&) {
                sqlite3_result_error_nomem(ctx);
            } catch (const std::exception& ex) {
                sqlite3_result_error(ctx, ex.what(), -1);
            } catch (...) {
                sqlite3_result_error(ctx, "SQLite function failed", -1);
            }
        }

        template<bool date>
        void component(sqlite3_context* ctx, int, sqlite3_value** args)
        {
            const calendar::Offset offset{sqlite3_value_int64(args[1])};
            const auto value = offset.local(Timestamp{sqlite3_value_int64(args[0])});
            sqlite3_result_int64(ctx, date ? value.day : value.tod);
        }

        void exact_integer(sqlite3_context* ctx, int, sqlite3_value** args)
        {
            // Overflow in SQLite's +, -, * or unary minus promotes to REAL.
            // Inspect the original storage class before any conversion.
            if (sqlite3_value_type(args[0]) == SQLITE_INTEGER)
                sqlite3_result_value(ctx, args[0]);
        }

        void real_result(sqlite3_context* ctx, int, sqlite3_value** args)
        {
            finite(ctx, sqlite3_value_double(args[0]));
        }

        void root(sqlite3_context* ctx, int, sqlite3_value** args)
        {
            finite(ctx, std::sqrt(sqlite3_value_double(args[0])));
        }

        void power(sqlite3_context* ctx, int, sqlite3_value** args)
        {
            finite(ctx, std::pow(sqlite3_value_double(args[0]), sqlite3_value_double(args[1])));
        }

        void floor_value(sqlite3_context* ctx, int, sqlite3_value** args)
        {
            finite(ctx, std::floor(sqlite3_value_double(args[0])));
        }

        void ceil_value(sqlite3_context* ctx, int, sqlite3_value** args)
        {
            finite(ctx, std::ceil(sqlite3_value_double(args[0])));
        }

        void length(sqlite3_context* ctx, int, sqlite3_value** args)
        {
            auto s = text(args[0]);
            sqlite3_int64 count{};
            while (!s.empty()) {
                advance(s);
                ++count;
            }
            sqlite3_result_int64(ctx, count);
        }

        void substring(sqlite3_context* ctx, int argc, sqlite3_value** args)
        {
            auto s = text(args[0]);
            auto start = sqlite3_value_int64(args[1]);
            if (start < 1 || (argc == 3 && sqlite3_value_int64(args[2]) < 0)) {
                sqlite3_result_text(ctx, "", 0, SQLITE_STATIC);
                return;
            }
            while (start-- > 1 && !s.empty())
                advance(s);
            auto result = s;
            if (argc == 3) {
                auto size = sqlite3_value_int64(args[2]);
                while (size-- > 0 && !s.empty())
                    advance(s);
                result = result.substr(0, result.size() - s.size());
            }
            sqlite3_result_text64(ctx, result.data(), result.size(), SQLITE_TRANSIENT, SQLITE_UTF8);
        }

        void bit_xor(sqlite3_context* ctx, int, sqlite3_value** args)
        {
            sqlite3_result_int64(ctx, sqlite3_value_int64(args[0]) ^ sqlite3_value_int64(args[1]));
        }

        void shift_count(sqlite3_context* ctx, int, sqlite3_value** args)
        {
            const auto count = sqlite3_value_int64(args[0]);
            if (count >= 0 && count <= 63)
                sqlite3_result_int64(ctx, count);
        }

        void like(sqlite3_context* ctx, int, sqlite3_value** args)
        {
            sqlite3_result_int(ctx, matches(text(args[0]), text(args[1])));
        }

    } // namespace


    int register_sqlite_functions(sqlite3* db)
    {
        struct Function {
            const char* name;
            int arity;
            void (*call)(sqlite3_context*, int, sqlite3_value**);
        };
        constexpr Function functions[]{
            {"lw_xor", 2, invoke<bit_xor>}, {"lw_shift_count", 1, invoke<shift_count>},
            {"lw_integer", 1, invoke<exact_integer>}, {"lw_real", 1, invoke<real_result>},
            {"lw_sqrt", 1, invoke<root>}, {"lw_power", 2, invoke<power>},
            {"lw_floor", 1, invoke<floor_value>}, {"lw_ceil", 1, invoke<ceil_value>},
            {"lw_length", 1, invoke<length>}, {"lw_substring", 2, invoke<substring>},
            {"lw_substring", 3, invoke<substring>}, {"lw_like", 2, invoke<like>},
            {"lw_date", 2, invoke<component<true>>}, {"lw_tod", 2, invoke<component<false>>}
        };
        for (const auto& f : functions) {
            const int rc = sqlite3_create_function_v2(db, f.name, f.arity, SQLITE_UTF8 | SQLITE_DETERMINISTIC,
                                                      nullptr, f.call, nullptr, nullptr, nullptr);
            if (rc != SQLITE_OK)
                return rc;
        }
        return SQLITE_OK;
    }


    int bind_sqlite_value(sqlite3_stmt* statement, int position, const Value& value)
    {
        return std::visit([&]<typename T>(const T& v) -> int {
            if constexpr (std::is_same_v<T, std::nullptr_t>)
                return sqlite3_bind_null(statement, position);
            else if constexpr (std::is_same_v<T, double>)
                return sqlite3_bind_double(statement, position, v);
            else if constexpr (std::is_same_v<T, std::string>)
                return sqlite3_bind_text64(statement, position, v.data(), v.size(), SQLITE_TRANSIENT, SQLITE_UTF8);
            else if constexpr (std::is_same_v<T, Binary>) {
                if (v.empty())
                    return sqlite3_bind_zeroblob(statement, position, 0);
                return sqlite3_bind_blob64(statement, position, v.data(), v.size(), SQLITE_TRANSIENT);
            } else if constexpr (std::is_same_v<T, Uuid>) {
                std::array<unsigned char, 16> bytes{};
                for (unsigned i = 0; i < 8; ++i) {
                    bytes[i] = static_cast<unsigned char>(v.high >> (56 - 8 * i));
                    bytes[i + 8] = static_cast<unsigned char>(v.low >> (56 - 8 * i));
                }
                return sqlite3_bind_blob(statement, position, bytes.data(), 16, SQLITE_TRANSIENT);
            } else if constexpr (std::is_same_v<T, Date>)
                return sqlite3_bind_int64(statement, position, calendar::number(v));
            else if constexpr (std::is_same_v<T, LocalDateTime>)
                return SQLITE_MISMATCH; // Resolved to Timestamp before binding.
            else if constexpr (std::is_same_v<T, Timestamp> || std::is_same_v<T, Duration> ||
                               std::is_same_v<T, TimeOfDay>)
                return sqlite3_bind_int64(statement, position, v.ns);
            else
                return sqlite3_bind_int64(statement, position, static_cast<sqlite3_int64>(v));
        }, value);
    }

} // namespace logweaver::impl::query
