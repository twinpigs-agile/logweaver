// File: tests/query/test_language.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/query/text.hpp"
#include "../../src/query/lexer.hpp"
#include "../../src/query/parameters.hpp"

#include <gtest/gtest.h>

#include <limits>


namespace logweaver::impl::query {

    namespace {

        Value literal_of(std::string_view source)
        {
            const auto tokens = lex(source);
            EXPECT_EQ(tokens.size(), 2u);
            EXPECT_EQ(tokens.front().kind, TokenKind::literal);
            return tokens.front().value;
        }

        TEST(WeaveQLLanguage, W4_A_BytesAndComments)
        {
            const auto tokens = lex("-- comment\r\n/* x\n */ '\xce\xb2' $HoSt @ERROR\nPID");
            ASSERT_EQ(tokens.size(), 5u);
            EXPECT_EQ(tokens[0].value, Value{"\xce\xb2"});
            EXPECT_EQ(tokens[0].span.line, 3u);
            EXPECT_EQ(tokens[0].span.end - tokens[0].span.begin, 4u);
            EXPECT_EQ(tokens[1].span.column, 9u);
            EXPECT_EQ(tokens[1].spelling, "$HoSt");
            EXPECT_EQ(tokens[2].kind, TokenKind::constant);
            EXPECT_EQ(tokens[3].span.line, 4u);
            for (auto s : {"/*open", "'\x80'", "-- \xc0\x80", "$1", "@", "==", ":x"})
                EXPECT_THROW((void)lex(s), SyntaxError) << s;
        }

        TEST(WeaveQLLanguage, W4_B_LiteralKinds)
        {
            EXPECT_EQ(literal_of("0xDEAD_BEEF"), Value{3735928559LL});
            EXPECT_EQ(literal_of("0b1010_1010"), Value{170});
            EXPECT_EQ(literal_of("1_000_000"), Value{1000000});
            EXPECT_EQ(literal_of("1.25e-6"), Value{1.25e-6});
            EXPECT_EQ(literal_of("2E+10"), Value{2e10});
            EXPECT_EQ(literal_of("'Can''t\\--/*'"), Value{"Can't\\--/*"});
            EXPECT_EQ(literal_of("E'a\\u0000b'"), Value{std::string("a\0b",3)});
            EXPECT_EQ(literal_of("E'\\n\\r\\t\\'\\\\\\U0001F642'"), Value{"\n\r\t'\\\xf0\x9f\x99\x82"});
            EXPECT_EQ(literal_of("X''"), Value{Binary{}});
            EXPECT_EQ(literal_of("x'00FF'"), (Value{Binary{std::byte{0},std::byte{255}}}));
            EXPECT_EQ(literal_of("U'550e8400-e29b-41d4-a716-446655440000'"),
                      (Value{Uuid{0x550e8400e29b41d4ULL,0xa716446655440000ULL}}));
            for (auto s : {"1_", "1__2","0x_FF","0b102","0x","1e","1e+","1e9999","9223372036854775809",
                           "'oops","E'\\q'","E'\\uD800'","E'\\U00110000'","X'F'","X'GH'","U'123'"})
                EXPECT_THROW((void)lex(s), SyntaxError) << s;
        }

        TEST(WeaveQLLanguage, W4_C_ExactTemporalLiterals)
        {
            EXPECT_EQ(literal_of("@2024-02-29"), (Value{Date{2024,2,29}}));
            EXPECT_EQ(literal_of("@14:30"), Value{TimeOfDay::hms(14,30)});
            EXPECT_EQ(literal_of("@14:30:01"), Value{TimeOfDay::hms(14,30,1)});
            EXPECT_EQ(literal_of("@14:30:15.123456789"), Value{TimeOfDay::hms(14,30,15,123456789)});
            const Date day{2026,12,1};
            const auto t = TimeOfDay::hms(14,30);
            EXPECT_EQ(literal_of("@2026-12-01T14:30"), (Value{LocalDateTime{day,t}}));
            EXPECT_EQ(literal_of("@2026-12-01T14:30:00Z"), (Value{LocalDateTime{day,t,0}}));
            EXPECT_EQ(literal_of("@2026-12-01T14:30+02:00"), (Value{LocalDateTime{day,t,120}}));
            EXPECT_EQ(literal_of("@2026-12-01T14:30:00-05:30"), (Value{LocalDateTime{day,t,-330}}));
            EXPECT_EQ(literal_of("@2026-12-01T14:30:15.1"),
                      (Value{LocalDateTime{day,TimeOfDay::hms(14,30,15,100000000)}}));
            EXPECT_EQ(lex("@2026-12-01T14:30-1h").size(),4u);
            EXPECT_EQ(lex("2026-12-01").size(),6u);
            for (const auto& [s,n] : std::vector<std::pair<std::string,std::int64_t>>{
                {"100ns",100}, {"250us",250000}, {"1.001ms",1001000}, {"0.25s",250000000},
                {"1h30m",5400000000000LL}, {"1.5h",5400000000000LL}, {"2d4h15m",188100000000000LL},
                {"3m20s500ms",200500000000LL}, {"2w",1209600000000000LL}, {"0.0000000001h",360}})
                EXPECT_EQ(literal_of(s), Value{Duration{n}}) << s;
            for (auto s : {"@2025-02-29","@24:00","@01:02:60","@01:02:00.0000000001","@2026-12-01T14:30+24:00",
                           "1m2h","1.5h1m","1s2s","1y","1.1ns","0.0000000001s","9999999999w"})
                EXPECT_THROW((void)lex(s), SyntaxError) << s;
        }

        TEST(WeaveQLLanguage, W4_B_SignsAndConstants)
        {
            const auto value = [](const char* s) { return std::get<Value>(parse_expression(s)); };
            EXPECT_EQ(value("-9223372036854775808"), Value{std::numeric_limits<std::int64_t>::min()});
            EXPECT_EQ(value("-0x8000000000000000"), value("-9223372036854775808"));
            EXPECT_EQ(value("-9223372036854775808ns"), Value{Duration{std::numeric_limits<std::int64_t>::min()}});
            EXPECT_EQ(value("9223372036854775807"), Value{std::numeric_limits<std::int64_t>::max()});
            EXPECT_EQ(value("TrUe"), Value{true});
            EXPECT_EQ(value("false"), Value{false});
            EXPECT_EQ(value("NuLl"), Value{nullptr});
            for (auto s : {"9223372036854775808","+9223372036854775808","-9223372036854775809"})
                EXPECT_THROW((void)parse_expression(s), SyntaxError);
            int i{};
            for (auto s : {"Trace","DEBUG","info","Warning","Error","critical","fatal","system"}) {
                const auto p = SemanticAnalyzer::analyze(parse_program(
                    std::string("LET $x = @") + s + "; time >= $NoW AND severity >= $X"));
                EXPECT_EQ(std::get<Value>(p.bindings[0].expression.node), Value{static_cast<Severity>(i++)});
            }
        }

        TEST(WeaveQLLanguage, W4_E_ForwardReferences)
        {
            const auto a = SemanticAnalyzer::analyze(parse_program(
                "LET $begin = $NOW - $Period; LET $period = 1h30m; TiMe >= $BEGIN;"));
            ASSERT_EQ(a.bindings.size(),2u);
            EXPECT_EQ(a.time_scope.lower.size(),1u);
            for (auto s : {"LET $now = 1; time >= $NOW", "LET $a = $B; LET $b = $a; time >= $NOW",
                           "LET $a = 1; LET $A = 2; time >= $NOW", "time >= @09:00", "time >= $missing",
                           "time >= $now AND 1 < pid > 3", "time >= $now AND severity & 1 = 0"})
                EXPECT_THROW((void)SemanticAnalyzer::analyze(parse_program(s)), SemanticError) << s;
        }

        TEST(WeaveQLLanguage, W4_D_Grammar)
        {
            const auto code = [](const char* s) { return std::get<Operation>(parse_expression(s)).opcode; };
            EXPECT_EQ(code("(pid,)"),Opcode::tuple);
            EXPECT_EQ(code("()"),Opcode::tuple);
            EXPECT_EQ(code("(pid + 1)"),Opcode::add);
            EXPECT_EQ(code("2026-12-01"),Opcode::subtract);
            EXPECT_EQ(code("pid NOT IN (123)"),Opcode::not_in);
            const auto chain = std::get<ComparisonChain>(parse_expression("1 < pid <= 3 < tid"));
            EXPECT_EQ(chain.operators.size(),3u);
            for (auto s : {"SELECT *", "WHERE true", "true;;", "pid BETWEEN 1 AND 2",
                           "true ORDER BY time", "true LIMIT 2", "{LET $x = 1; true}", "true = true = true"})
                EXPECT_THROW((void)parse_program(s), SyntaxError) << s;
        }

        TEST(WeaveQLLanguage, W4_I_DiagnosticLocations)
        {
            using S = SemanticErrorCode;
            auto check = [](std::string source, S code, std::string_view focus) {
                try {
                    (void)analyze_text(source);
                    FAIL() << source;
                } catch (const SemanticError& e) {
                    EXPECT_EQ(e.code, code) << source << e.what();
                    EXPECT_NE(e.span.line, 0u);
                    EXPECT_EQ(source.substr(e.span.begin, e.span.end-e.span.begin), focus) << source;
                }
            };
            check("time >= $NOW - 1h\nAND severity >= @eror", S::unknown_constant, "@eror");
            check("time >= $NOW AND bogus = 0", S::unknown_field, "bogus");
            check("time >= $NOW AND FIRST({}).bogus = 0", S::unknown_field, "bogus");
            check("time >= $NOW AND severity = (@eror)", S::unknown_constant, "@eror");
            check("time >= $missing", S::undefined_variable, "$missing");
            check("LET $NOW = 1; true", S::reserved_binding, "$NOW");
            check("LET $x = 1; LET $X = 2; true", S::duplicate_binding, "$X");
            check("pid = 3", S::missing_time_lower_bound, "pid = 3");
            check("time >= $NOW AND pid + 'oops' > 0", S::type_mismatch, "pid + 'oops'");
            check("time >= $NOW AND 1 < pid > 0", S::mixed_directions, "1 < pid > 0");
            check("time >= $NOW AND COUNT(({}.hostname,{}.pid)) > 1", S::unrelated_collections, "({}.hostname,{}.pid)");
            try {
                (void)parse_expression("-- edit\r\n'\xce\xb2' = oops(1)");
                FAIL();
            } catch (const SyntaxError& e) {
                EXPECT_EQ(e.code, SyntaxCode::unknown_function);
                EXPECT_EQ(e.span, (SourceSpan{16,20,2,7}));
            }
            const auto plan = analyze_text("time >= $now - $window", {{"window",{ScalarType::duration}}});
            try {
                (void)bind_parameters(plan, {});
                FAIL();
            } catch (const SemanticError& e) {
                EXPECT_EQ(e.code, S::missing_parameter);
                EXPECT_EQ(e.span.begin, 15u);
            }
        }

        TEST(WeaveQLLanguage, W4_I_EditorLimits)
        {
            auto check = [](std::string source, SyntaxCode code) {
                try {
                    (void)parse_program(source);
                    FAIL();
                } catch (const SyntaxError& e) {
                    EXPECT_EQ(e.code, code) << e.what();
                    EXPECT_EQ(e.span.line, 1u);
                }
            };
            check("", SyntaxCode::incomplete_expression);
            check("time >= ", SyntaxCode::incomplete_expression);
            check("(true", SyntaxCode::missing_delimiter);
            check("true false", SyntaxCode::unexpected_token);
            check(std::string(200, '(') + "true" + std::string(200, ')'), SyntaxCode::complexity_limit);
            check(std::string(1024*1024+1, ' '), SyntaxCode::complexity_limit);
            std::string sum = "1";
            for (int i = 0; i < 100; ++i) sum += "+1";
            check(sum, SyntaxCode::complexity_limit);
            std::string bindings = "LET $x0 = 0; ";
            for (int i = 1; i < 90; ++i)
                bindings += "LET $x" + std::to_string(i) + " = $x" + std::to_string(i-1) + " + 1; ";
            try {
                (void)analyze_text(bindings + "time >= $now AND pid = $x89");
                FAIL();
            } catch (const SemanticError& e) {
                EXPECT_EQ(e.code, SemanticErrorCode::complexity_limit);
            }
        }

        // Compare typed trees including operand order, nullability and NOCASE.
        // The outer NULL test lets navigation analyze non-Boolean fragments too.
        void grouping(std::string_view text, Expression expected, ScalarType type = ScalarType::boolean)
        {
            SCOPED_TRACE(std::string(text));
            const auto program = parse_program("time >= $NOW");
            const auto inspect = [&](Expression input) {
                const auto search = SemanticAnalyzer::analyze_search(program, op(Opcode::is_null, std::move(input)));
                return std::get<AnalyzedOperation>(search.navigation().node).operands.front();
            };
            const auto actual = inspect(parse_expression(text));
            EXPECT_EQ(actual, inspect(std::move(expected)));
            EXPECT_EQ(std::get<ScalarType>(actual.type.shape), type);
        }

        TEST(WeaveQLLanguage, W41_A_LogicalNot)
        {
            using enum Opcode;
            const Value yes{true}, no{false};
            const auto p = op(equal, Field::pid, Value{10});
            grouping("NOT TRUE", op(logical_not, yes));
            grouping("NOT NOT TRUE", op(logical_not, op(logical_not, yes)));
            grouping("NOT pid = 10", op(logical_not, p));
            grouping("NOT pid IN (1, 2)", op(logical_not, op(in, Field::pid, op(list, Value{1}, Value{2}))));
            grouping("NOT message LIKE '%error%'", op(logical_not, op(like, Field::message, Value{"%error%"})));
            grouping("NOT (pid = 10 OR pid = 20)", op(logical_not, op(logical_or, p, op(equal, Field::pid, Value{20}))));
            grouping("TRUE = (NOT FALSE)", op(equal, yes, op(logical_not, no)));
            grouping("TRUE = (NOT (FALSE = FALSE))", op(equal, yes, op(logical_not, op(equal, no, no))));
            grouping("TRUE OR FALSE OR TRUE AND NOT FALSE AND TRUE",
                     op(logical_or, op(logical_or, yes, no), op(logical_and, op(logical_and, yes, op(logical_not,no)),yes)));
            for (auto s : {"a < NOT b", "a < b < NOT c", "a IN NOT b", "a LIKE NOT b", "a + NOT b",
                           "a || NOT b", "~NOT a", "-NOT a", "a & NOT b", "a * NOT b"})
                EXPECT_THROW((void)parse_expression(s), SyntaxError) << s;
        }

        TEST(WeaveQLLanguage, W41_B_NullPredicates)
        {
            using enum Opcode;
            const auto missing = op(is_null, Field::message);
            const auto present = op(is_not_null, Field::message);
            grouping("message IS NULL", missing);
            grouping("message IS NOT NULL", present);
            grouping("NOT message IS NULL", op(logical_not, missing));
            grouping("(message IS NULL) = TRUE", op(equal, missing, Value{true}));
            grouping("(message IS NOT NULL) = FALSE", op(equal, present, Value{false}));
            grouping("(pid = 10) IS NOT NULL", op(is_not_null, op(equal, Field::pid, Value{10})));
            grouping("message IS NULL IS NOT NULL IS NULL", op(is_null, op(is_not_null, missing)));
            for (auto s : {"pid IS NULL + 1", "pid IS NOT NULL & 1", "pid IS NULL IN (TRUE)",
                           "pid IS NULL IS NULL NOT IN (FALSE)", "pid IS NULL < TRUE"})
                EXPECT_THROW((void)parse_expression(s), SyntaxError) << s;
            EXPECT_NO_THROW((void)parse_expression("(pid IS NULL) + 1"));
            EXPECT_THROW((void)analyze_navigation("time >= $NOW", "(pid IS NULL) + 1"), SemanticError);
        }

        TEST(WeaveQLLanguage, W41_C_Chains)
        {
            using enum Opcode;
            grouping("1 < pid <= 3", ComparisonChain{{Value{1},Field::pid,Value{3}}, {less,less_equal}});
            grouping("(pid = 1) = (tid > 2)", op(equal,op(equal,Field::pid,Value{1}),op(greater,Field::tid,Value{2})));
            for (auto s : {"a = b = c", "a != b < c", "a < b = c", "a >= b <> c", "a IN (1) = TRUE"})
                EXPECT_THROW((void)parse_expression(s), SyntaxError) << s;
            const auto mixed = parse_expression("1 < pid > 3");
            EXPECT_EQ(std::get<ComparisonChain>(mixed).operators, (std::vector<Opcode>{less,greater}));
            try {
                (void)SemanticAnalyzer::analyze_search(parse_program("time >= $NOW"), mixed);
                FAIL();
            } catch (const SemanticError& e) {
                EXPECT_EQ(e.code, SemanticErrorCode::mixed_directions);
            }
        }

        TEST(WeaveQLLanguage, W41_D_Arithmetic)
        {
            using enum Opcode;
            const Value a{1}, b{2}, c{3};
            struct Case { const char* text; Expression expected; ScalarType type{ScalarType::integer}; };
            for (const auto& t : std::vector<Case>{
                {"1 + 2 * 3", op(add,a,op(multiply,b,c))},
                {"(1 + 2) * 3", op(multiply,op(add,a,b),c)},
                {"10 - 3 - 2", op(subtract,op(subtract,Value{10},c),b)},
                {"20 / 5 / 2", op(divide,op(divide,Value{20},Value{5}),b), ScalarType::real},
                {"-2 * 3", op(multiply,op(negate,b),c)},
                {"-(2 + 3)", op(negate,op(add,b,c))},
                {"~1 & 255", op(bit_and,op(bit_not,a),Value{255})},
                {"1 << 2 + 1", op(shift_left,a,op(add,b,a))},
                {"+-~1 % 2", op(modulo,op(positive,op(negate,op(bit_not,a))),b)},
                {"1 | 2 ^ 3 >> 1", op(shift_right,op(bit_xor,op(bit_or,a,b),c),a)}})
                grouping(t.text,t.expected,t.type);

            // Valid syntax alone, independently of incompatible operand types.
            const auto tree = std::get<Operation>(parse_expression("1 * -2 || 3 || 4"));
            ASSERT_EQ(tree.opcode, multiply);
            const auto& rhs = std::get<Operation>(tree.operands.at(1));
            ASSERT_EQ(rhs.opcode, concat);
            const auto& nested = std::get<Operation>(rhs.operands.at(0));
            ASSERT_EQ(nested.opcode, concat);
            EXPECT_EQ(std::get<Operation>(nested.operands.at(0)).opcode, negate);
        }

        TEST(WeaveQLLanguage, W41_E_ModifierScope)
        {
            using enum Opcode;
            const Expression match = Operation{contains,{Field::message,Value{"error"}},true};
            grouping("message CONTAINS 'error' NOCASE",match);
            for (auto s : {"message NOT CONTAINS 'error' NOCASE","NOT message CONTAINS 'error' NOCASE"})
                grouping(s,op(logical_not,match));
            grouping("message LIKE '%error%' NOCASE AND pid = 10",
                     op(logical_and,Operation{like,{Field::message,Value{"%error%"}},true},op(equal,Field::pid,Value{10})));
            grouping("hostname IN ('A', 'B') NOCASE",Operation{in,{Field::hostname,op(list,Value{"A"},Value{"B"})},true});
            grouping("(hostname, pid) IN (('A', 1), ('B', 2)) NOCASE",
                     Operation{in,{op(tuple,Field::hostname,Field::pid),
                         op(list,op(tuple,Value{"A"},Value{1}),op(tuple,Value{"B"},Value{2}))},true});
            for (auto s : {"message NOCASE", "a LIKE b NOCASE NOCASE", "a = b NOCASE + 1",
                           "a IN (1) & 1", "a NOT IN (1) * 2", "a NOT = b", "a STARTS b"})
                EXPECT_THROW((void)parse_expression(s), SyntaxError) << s;
        }

        TEST(WeaveQLLanguage, W41_F_TemporalGrouping)
        {
            using enum Opcode;
            const Variable now{"NOW"};
            const Value hour{Duration{3'600'000'000'000LL}}, half{Duration{1'800'000'000'000LL}};
            const Date day{2026,12,1};
            const auto at = TimeOfDay::hms(14,30);
            grouping("$NOW - 1h",op(subtract,now,hour),ScalarType::timestamp);
            grouping("$NOW - 1h30m",op(subtract,now,Value{Duration{5'400'000'000'000LL}}),ScalarType::timestamp);
            grouping("$NOW - (1h + 30m)",op(subtract,now,op(add,hour,half)),ScalarType::timestamp);
            grouping("@2026-12-01T14:30-1h",op(subtract,Value{LocalDateTime{day,at}},hour),ScalarType::timestamp);
            grouping("@2026-12-01T14:30-01:00",Value{LocalDateTime{day,at,-60}},ScalarType::timestamp);
            grouping("@2026-12-01 <= time < @2027-01-01",
                     ComparisonChain{{Value{day},Field::time,Value{Date{2027,1,1}}},{less_equal,less}});
            grouping("@18:00 > local_time >= @09:00",
                     ComparisonChain{{Value{TimeOfDay::hms(18,0)},Field::local_time,Value{TimeOfDay::hms(9,0)}},
                                     {greater,greater_equal}});
        }

        TEST(WeaveQLLanguage, W41_G_SourceSpans)
        {
            struct Case { const char* text; SourceSpan span; bool navigation{}; };
            for (const auto& t : std::vector<Case>{
                {"time >= @2026-01-01 AND TRUE = NOT FALSE",{31,34,1,32}},
                {"time >= @2026-01-01 AND local_time IS NULL = TRUE",{43,44,1,44}},
                {"time >= @2026-01-01 AND TRUE = NOT FALSE = FALSE",{31,34,1,32}},
                {"time >= $NOW\r\nAND pid IS NULL >= 1",{30,32,2,17}},
                {"'\xce\xb2' = '\xce\xb2' AND TRUE = NOT FALSE",{23,26,1,22}},
                {"(TRUE = NOT FALSE)",{8,11,1,9}},
                {"LET $x = TRUE = NOT FALSE; time >= $NOW",{16,19,1,17}},
                {"EXISTS({pid IS NULL = TRUE})",{20,21,1,21}},
                {"TRUE = NOT FALSE",{7,10,1,8},true},
                {"pid IN (1, 2) * 3",{14,15,1,15},true},
                {"message LIKE 'a' NOCASE || 'x'",{24,26,1,25},true}}) {
                SCOPED_TRACE(t.text);
                try {
                    if (t.navigation) (void)analyze_navigation("time >= $NOW",t.text);
                    else (void)parse_program(t.text);
                    FAIL();
                } catch (const SyntaxError& e) {
                    EXPECT_EQ(e.code,SyntaxCode::unexpected_token);
                    EXPECT_EQ(e.span,t.span);
                }
            }
        }

        TEST(WeaveQLLanguage, W41_H_ProductionBoundaries)
        {
            for (auto s : {"LET $p = 1; time >= $NOW AND pid = $p;", "time >= $NOW",
                           "time >= $NOW AND LOWER(TRIM(FIRST({EXISTS({pid=1}) ORDER BY time DESC, pid ASC LIMIT 2}).hostname)) = 'a'",
                           "time >= $NOW AND FIRST({LIMIT 1}).local_time.date = @2026-01-01"})
                EXPECT_NO_THROW((void)analyze_text(s)) << s;
            for (auto s : {"LET $p = 1 time >= $NOW", "LET $p = 1;", "TRUE;;", "TRUE;", "LET $p = 1; TRUE",
                           "[1,]", "(1,2,)", "FIRST({}).(pid,)", "{ORDER BY pid,}", "{LIMIT 1 ORDER BY pid}",
                           "{ORDER BY pid LIMIT -1}", "{LIMIT 1.5}", "{LIMIT 9223372036854775808}"})
                EXPECT_THROW((void)parse_expression(s),SyntaxError) << s;
            EXPECT_THROW((void)parse_program("LET $p = 1 time >= $NOW"),SyntaxError);
            EXPECT_THROW((void)parse_program("LET $p = 1;"),SyntaxError);
            EXPECT_NO_THROW((void)analyze_navigation("time >= $NOW","NOT (pid = 1 OR pid = 2)"));
        }

    } // namespace

} // namespace logweaver::impl::query
