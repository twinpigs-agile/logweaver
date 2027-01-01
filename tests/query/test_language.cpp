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

    } // namespace

} // namespace logweaver::impl::query
