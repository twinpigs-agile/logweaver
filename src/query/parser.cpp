// File: src/query/parser.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "parser.hpp"
#include "names.hpp"

#include <algorithm>
#include <array>


namespace logweaver::impl::query {

    namespace {

        using enum Opcode;
        using Code = SyntaxCode;
        using Kind = TokenKind;
        using View = std::string_view;

        struct Operator {
            View name;
            Opcode code;
            int precedence;
        };

        constexpr Operator infix[]{
            {"or",logical_or,1}, {"and",logical_and,2}, {"is",is_null,4},
            {"=",equal,5}, {"!=",not_equal,5}, {"<>",not_equal,5},
            {"<",less,5}, {"<=",less_equal,5}, {">",greater,5}, {">=",greater_equal,5},
            {"in",in,5}, {"like",like,5}, {"contains",contains,5},
            {"starts",starts_with,5}, {"ends",ends_with,5},
            {"&",bit_and,6}, {"|",bit_or,6}, {"^",bit_xor,6}, {"<<",shift_left,6}, {">>",shift_right,6},
            {"+",add,7}, {"-",subtract,7}, {"*",multiply,8}, {"/",divide,8}, {"%",modulo,8}, {"||",concat,9}
        };

        struct Function { View name; Opcode code; };
        constexpr Function functions[]{
            {"count",count}, {"first",first}, {"last",last}, {"single",single}, {"exists",exists},
            {"min",min}, {"max",max}, {"sum",sum}, {"avg",avg},
            {"length",length}, {"substring",substring}, {"lower",lower}, {"upper",upper}, {"trim",trim},
            {"concat",concat}, {"abs",Opcode::abs}, {"round",Opcode::round}, {"floor",Opcode::floor},
            {"ceil",Opcode::ceil}, {"sqrt",Opcode::sqrt}, {"power",power},
            {"contains",contains}, {"starts_with",starts_with}, {"ends_with",ends_with}, {"like",like}
        };

        bool ordered(Opcode code) { return code >= less && code <= greater_equal; }

        // Height also limits left-associated trees built without parser recursion.
        struct Term {
            Expression value;
            unsigned height{1};
        };

        struct Arguments {
            std::vector<Expression> items;
            unsigned height{1};
            void append(Term term)
            {
                height = std::max(height, term.height + 1);
                items.push_back(std::move(term.value));
            }
        };

        class Parser {
        public:
            explicit Parser(View source) : tokens_(lex(source)) {}
            Program program();
            Expression standalone();

        private:
            std::vector<Token> tokens_;
            std::size_t index_{};
            unsigned depth_{};

            Token& token() { return tokens_[index_]; }
            View key(std::size_t ahead = 0)
            {
                const auto& t = tokens_[index_ + ahead];
                if (t.kind == Kind::word) {
                    normalized_ = folded(t.spelling);
                    return normalized_;
                }
                return t.kind == Kind::symbol ? View{t.spelling} : View{};
            }
            std::string normalized_;
            bool take(View name)
            {
                if (key() != name) return false;
                ++index_;
                return true;
            }
            void expect(View name)
            {
                if (take(name)) return;
                const bool delimiter = name == ")" || name == "]" || name == "}" || name == ";";
                throw SyntaxError(delimiter ? Code::missing_delimiter : Code::unexpected_token,
                                  token().span, "Expected " + std::string(name), std::string(name));
            }
            const Token& name(Kind kind = Kind::word)
            {
                if (token().kind != kind)
                    throw SyntaxError(Code::unexpected_token, token().span, "Expected name", "identifier");
                return tokens_[index_++];
            }
            void finish()
            {
                if (token().kind != Kind::end)
                    throw SyntaxError(Code::unexpected_token, token().span, "Unexpected token " + token().spelling);
            }
            Term mark(SourceSpan start, Term term)
            {
                start.end = tokens_[index_ - 1].span.end;
                if (term.height > 64)
                    throw SyntaxError(Code::complexity_limit, start, "Expression tree exceeds 64 levels");
                if (!term.value.span.line)
                    term.value.span = start;
                return term;
            }
            Term expression(int minimum = 1);
            Term prefix(int minimum);
            Term primary();
            Term projection(Term base);
            Term selection();
            Term arguments(Opcode code, View closing, bool grouping = false);
            Term comparison(Term left, Opcode code, bool negative);
            const Operator* binary();
        };

        const Operator* Parser::binary()
        {
            const auto spelling = key(key() == "not" ? 1 : 0);
            for (const auto& item : infix)
                if (item.name == spelling) return &item;
            return nullptr;
        }

        Term Parser::arguments(Opcode code, View closing, bool grouping)
        {
            Arguments args;
            if (!take(closing)) {
                args.append(expression());
                if (grouping && !take(",")) {
                    expect(closing);
                    return {std::move(args.items.front()), args.height - 1};
                }
                if (grouping) {
                    if (!take(closing)) {
                        do { args.append(expression()); } while (take(","));
                        expect(closing);
                    }
                } else {
                    while (take(",")) args.append(expression());
                    expect(closing);
                }
            }
            return {Operation{code, std::move(args.items)}, args.height};
        }

        Term Parser::selection()
        {
            Query q;
            unsigned height = 1;
            if (key() != "}" && key() != "order" && key() != "limit") {
                auto predicate = expression();
                height = predicate.height + 1;
                q.predicate = std::move(predicate.value);
            }
            if (take("order")) {
                expect("by");
                do {
                    auto term = expression();
                    height = std::max(height, term.height + 1);
                    auto direction = Direction::ascending;
                    if (take("desc")) direction = Direction::descending;
                    else take("asc");
                    q.order_by.push_back({std::move(term.value), direction});
                } while (take(","));
            }
            if (take("limit")) {
                const auto* limit = std::get_if<std::int64_t>(&token().value);
                if (!limit || *limit < 0)
                    throw SyntaxError(Code::invalid_literal, token().span, "Expected nonnegative integer LIMIT");
                q.limit = static_cast<std::uint64_t>(*limit);
                ++index_;
            }
            expect("}");
            return {subquery(std::move(q)), height};
        }

        Term Parser::primary()
        {
            auto& t = token();
            if (take("(")) return arguments(tuple, ")", true);
            if (take("[")) return arguments(list, "]");
            if (take("{")) return selection();
            if (t.kind == Kind::end)
                throw SyntaxError(Code::incomplete_expression, t.span, "Expected expression", "expression");
            if (t.kind == Kind::literal) {
                if (t.requires_minus) throw SyntaxError(Code::invalid_literal, t.span, "Positive literal out of range");
                ++index_;
                return {std::move(t.value)};
            }
            if (t.kind == Kind::variable || t.kind == Kind::constant) {
                ++index_;
                if (t.kind == Kind::variable) return {Variable{t.spelling.substr(1)}};
                return {NamedConstant{t.spelling.substr(1)}};
            }
            if (t.kind != Kind::word)
                throw SyntaxError(Code::unexpected_token, t.span, "Expected expression", "expression");
            const auto id = folded(t.spelling);
            ++index_;
            if (id == "true" || id == "false") return {Value{id == "true"}};
            if (id == "null") return {Value{nullptr}};
            if (take("(")) {
                for (const auto& f : functions)
                    if (id == f.name) return arguments(f.code, ")");
                throw SyntaxError(Code::unknown_function, t.span, "Unknown function " + t.spelling);
            }
            return {NamedField{t.spelling}};
        }

        Term Parser::projection(Term base)
        {
            if (!take("(")) {
                const auto& field = name();
                const auto id = folded(field.spelling);
                if (id == "date" || id == "tod")
                    return {op(id == "date" ? extract_date : extract_tod, std::move(base.value)), base.height + 1};
                return {FieldAccess{std::make_shared<const Expression>(std::move(base.value)),
                                    NamedField{field.spelling}, field.span}, base.height + 1};
            }
            const auto shared = std::make_shared<const Expression>(std::move(base.value));
            Operation fields{tuple, {}};
            do {
                const auto& field = name();
                auto& item = fields.operands.emplace_back(FieldAccess{shared, NamedField{field.spelling}});
                item.span = field.span;
            } while (take(","));
            expect(")");
            return {std::move(fields), base.height + 2};
        }

        Term Parser::prefix(int minimum)
        {
            constexpr int logical_not_precedence = 3;
            if (key() == "not") {
                if (minimum > logical_not_precedence)
                    throw SyntaxError(Code::unexpected_token, token().span, "Parenthesize the NOT expression");
                ++index_;
                auto arg = expression(logical_not_precedence);
                return {op(logical_not, std::move(arg.value)), arg.height + 1};
            }
            if (key() == "-" || key() == "+" || key() == "~") {
                const auto code = key() == "-" ? negate : key() == "+" ? positive : bit_not;
                ++index_;
                if (code == negate && token().requires_minus)
                    return {std::move(tokens_[index_++].value)};
                auto arg = expression(10);
                return {op(code, std::move(arg.value)), arg.height + 1};
            }
            const auto start = token().span;
            auto term = mark(start, primary());
            while (take(".")) term = mark(start, projection(std::move(term)));
            return term;
        }

        Term Parser::comparison(Term left, Opcode code, bool negative)
        {
            if (negative && code != in && code != like && code != contains && code != starts_with && code != ends_with)
                throw SyntaxError(Code::unexpected_token, tokens_[index_ - 1].span, "Expected IN or text match after NOT");
            if (code == starts_with || code == ends_with) expect("with");
            Arguments args;
            args.append(std::move(left));
            if (code == in && take("(")) {
                const auto open = tokens_[index_ - 1].span;
                args.append(mark(open, arguments(list, ")")));
            } else
                args.append(expression(6));
            std::vector<Opcode> edges;
            if (ordered(code)) {
                edges.push_back(code);
                while (const auto* next = binary()) {
                    if (!ordered(next->code) || key() == "not") break;
                    ++index_;
                    edges.push_back(next->code);
                    args.append(expression(6));
                }
            }
            const bool nocase = take("nocase");
            if (edges.size() > 1)
                return {ComparisonChain{std::move(args.items), std::move(edges), nocase}, args.height};
            if (negative && code == in)
                return {Operation{not_in, std::move(args.items), nocase}, args.height};
            Expression result = Operation{code, std::move(args.items), nocase};
            if (negative) return {op(logical_not, std::move(result)), args.height + 1};
            return {std::move(result), args.height};
        }

        Term Parser::expression(int minimum)
        {
            const auto start = token().span;
            if (++depth_ > 32)
                throw SyntaxError(Code::complexity_limit, start, "Expression nesting exceeds 32");
            auto left = mark(start, prefix(minimum));
            bool predicate_closed = false;
            while (const auto* item = binary()) {
                if (item->precedence < minimum) break;
                // A completed comparison or NULL test can only take further
                // NULL tests or logical operators. Grouping starts a fresh expression.
                if (predicate_closed && item->precedence >= 5)
                    throw SyntaxError(Code::unexpected_token, token().span, "Parenthesize the preceding predicate");
                const bool negative = take("not");
                if (negative && item->precedence != 5)
                    throw SyntaxError(Code::unexpected_token, token().span, "Expected IN or text match");
                ++index_;
                if (item->code == is_null) {
                    predicate_closed = true;
                    const bool invert = take("not");
                    expect("null");
                    left = {op(invert ? is_not_null : is_null, std::move(left.value)), left.height + 1};
                } else if (item->precedence == 5) {
                    predicate_closed = true;
                    left = comparison(std::move(left), item->code, negative);
                } else {
                    auto right = expression(item->precedence + 1);
                    left = {op(item->code, std::move(left.value), std::move(right.value)),
                            1 + std::max(left.height, right.height)};
                }
                left = mark(start, std::move(left));
            }
            --depth_;
            return left;
        }

        Program Parser::program()
        {
            Program p;
            while (take("let")) {
                const auto& variable = name(Kind::variable);
                expect("=");
                p.bindings.push_back({variable.spelling.substr(1), expression().value, variable.span});
                expect(";");
            }
            p.query.predicate = expression().value;
            take(";");
            finish();
            return p;
        }

        Expression Parser::standalone()
        {
            auto result = expression();
            finish();
            return std::move(result.value);
        }

    } // namespace

    Program parse_program(std::string_view text) { return Parser(text).program(); }
    Expression parse_expression(std::string_view text) { return Parser(text).standalone(); }

} // namespace logweaver::impl::query
