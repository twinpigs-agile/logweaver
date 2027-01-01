// File: tests/query/test_sql.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/query/parser.hpp"
#include "../../src/query/sqlitegenerator.hpp"
#include "../../src/query/sqlitefunctions.hpp"
#include "../../src/query/sqlitelayout.hpp"
#include "../../src/daemon/sqlitedatabase.hpp"
#include "../../src/platform/clock.hpp"
#include "../daemon/sql.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <limits>
#include <string_view>
#include <type_traits>


namespace logweaver::impl::query {

    namespace {

        using enum Opcode;
        using Ids = std::vector<std::int64_t>;
        using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
        namespace fs = std::filesystem;
        constexpr auto low = std::numeric_limits<std::int64_t>::min();
        constexpr auto high = std::numeric_limits<std::int64_t>::max();

        Value time_at(std::int64_t ns) { return Timestamp{ns}; }
        Value span_of(std::int64_t ns) { return Duration{ns}; }

        Expression since(std::int64_t time = 0) { return op(greater_equal, Field::time, time_at(time)); }

        DeliveryContext history(std::int64_t horizon = 8, std::uint64_t limit = 20,
                                std::optional<std::int64_t> position = {}, Direction dir = Direction::ascending)
        {
            return {HistoricalPage{horizon, position, dir}, limit};
        }

        constexpr auto desc = Direction::descending;

        class WeaveQLSql : public ::testing::Test {
        protected:
            const fs::path directory = fs::temp_directory_path() /
                ("LogWeaverQuery" + std::to_string(platform::new_uuid().low));
            const fs::path file = directory / "logweaver.db";
            std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db{nullptr, sqlite3_close};
            SQLiteGenerator sqlite;
            const SqlGenerator& generator = sqlite;
            bool created{};

            void SetUp() override
            {
                created = fs::create_directory(directory);
                ASSERT_TRUE(created);
                daemon::SQLiteDatabase{directory};
                sqlite3* handle{};
                const auto path = file.u8string();
                const int rc = sqlite3_open_v2(reinterpret_cast<const char*>(path.c_str()), &handle,
                                               SQLITE_OPEN_READONLY, nullptr);
                db.reset(handle);
                ASSERT_EQ(rc, SQLITE_OK);
                ASSERT_EQ(register_sqlite_functions(db.get()), SQLITE_OK);
            }

            void TearDown() override
            {
                db.reset();
                if (created)
                    fs::remove_all(directory);
            }

            // Synthetic rows in the actual schema. Event order differs from occurrence time.
            void seed()
            {
                daemon::Sql(file).exec(R"(
                    WITH samples(i,t,p,h) AS (VALUES
                        (1,40,1,'a'), (2,10,1,'b'), (3,30,2,'a'), (4,20,2,'b'),
                        (5,20,1,'a'), (6,50,3,'a'), (7,70,2,'a'), (8,60,1,'b'))
                    INSERT INTO events
                    SELECT X'01020304050607081112131415161718', 100+i, 200+i, 3, t+7, t-2, 2, t,
                           h, 'app', p, i+10, i-1, CASE WHEN i%2=1 THEN 'odd' ELSE 'even' END,
                           CASE WHEN i=1 THEN CAST(X'4100CEB25F25' AS TEXT)
                                WHEN i=2 THEN 'it''s (fine)?' ELSE '' END,
                           'raw', CASE WHEN i=1 THEN X'0001FF' ELSE X'' END, NULL, i
                    FROM samples;
                    UPDATE database_state SET last_ingestion_id=8;
                )");
            }

            void append(std::int64_t id, std::int64_t time)
            {
                const auto i = std::to_string(id);
                const auto t = std::to_string(time);
                daemon::Sql(file).exec(("INSERT INTO events SELECT storage_id, " + i + ", record_crc, ring, " +
                    t + ", " + t + ", 0, " + t + ", hostname, process, pid, tid, severity, tag, message,"
                    " format, blob, utc_offset_minutes, " + i + " FROM events WHERE ingestion_id=1;"
                    " UPDATE database_state SET last_ingestion_id=" + i).c_str());
            }

            GeneratedQuery compile(Expression predicate, DeliveryContext page = history(), std::int64_t now = 50)
            {
                return generator.generate(SemanticAnalyzer::analyze({.query = {std::move(predicate)}}),
                                          QueryContext{Timestamp{now}}, page);
            }

            void truth(const Expression& expression, std::optional<bool> expected)
            {
                const auto page = history(8, 1);
                const auto matches = [&](const Expression& test, bool yes) {
                    EXPECT_EQ(select(test, page), yes ? Ids{1} : Ids{});
                };
                matches(expression, expected == true);
                matches(op(logical_not, expression), expected == false);
                matches(op(is_null, expression), !expected.has_value());
                matches(op(is_not_null, expression), expected.has_value());
            }

            // The table supplies the mathematical relation independently of
            // C++ mixed comparisons, which would first round the integer.
            void numeric_pair(const Value& a, const Value& b, std::optional<int> relation)
            {
                const auto expected = [&](bool value) -> std::optional<bool> {
                    if (!relation)
                        return {};
                    return value;
                };
                const auto r = relation.value_or(0);
                const auto operators = [&](const Expression& lhs, const Expression& rhs) {
                    truth(op(equal, lhs, rhs), expected(r == 0));
                    truth(op(not_equal, lhs, rhs), expected(r != 0));
                    truth(op(less, lhs, rhs), expected(r < 0));
                    truth(op(less_equal, lhs, rhs), expected(r <= 0));
                    truth(op(greater, lhs, rhs), expected(r > 0));
                    truth(op(greater_equal, lhs, rhs), expected(r >= 0));
                };
                operators(a, b);
                const auto left = op(tuple, a);
                const auto right = op(tuple, b);
                operators(left, right);
                operators(op(tuple, left), op(tuple, right));
                truth(op(logical_not, op(not_equal, a, b)), expected(r == 0));
                truth(op(in, a, op(list, b)), expected(r == 0));
                truth(op(not_in, a, op(list, b)), expected(r != 0));
                truth(op(in, op(tuple, left), op(list, op(tuple, right))), expected(r == 0));
            }

            void inspect(const std::string& label, const GeneratedQuery& query, const Ids& expected,
                                     bool simple = true)
            {
                SCOPED_TRACE(label);
                EXPECT_EQ(run(query), expected);
                auto stmt = prepare(query, true);
                std::string plan;
                int rc;
                while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
                    plan += reinterpret_cast<const char*>(sqlite3_column_text(stmt.get(), 3));
                    plan += "\n";
                }
                ASSERT_EQ(rc, SQLITE_DONE);
                RecordProperty(label, plan);
                RecordProperty(label + "_sql", query.sql);
                if (simple) {
                    EXPECT_NE(plan.find("SEARCH"), plan.npos) << plan;
                    EXPECT_TRUE(plan.find("INTEGER PRIMARY KEY") != plan.npos ||
                                plan.find("events_cover") != plan.npos ||
                                plan.find("events_utc_ns") != plan.npos) << plan;
                    EXPECT_EQ(query.sql.find("OFFSET"), query.sql.npos);
                }
            }

            void verify_slots(sqlite3_stmt* statement, const GeneratedQuery& query)
            {
                ASSERT_EQ(sqlite3_bind_parameter_count(statement), static_cast<int>(query.parameters.size()));
                for (int i = 1; i <= sqlite3_bind_parameter_count(statement); ++i) {
                    const auto name = "?" + std::to_string(i);
                    EXPECT_STREQ(sqlite3_bind_parameter_name(statement, i), name.c_str());
                    EXPECT_EQ(sqlite3_bind_parameter_index(statement, name.c_str()), i);
                }
            }

            Statement prepare(const GeneratedQuery& query, bool explain = false)
            {
                const auto sql = (explain ? "EXPLAIN QUERY PLAN " : "") + query.sql;
                sqlite3_stmt* raw{};
                const char* tail{};
                const int rc = sqlite3_prepare_v2(db.get(), sql.c_str(), -1, &raw, &tail);
                Statement statement(raw, sqlite3_finalize);
                if (rc != SQLITE_OK)
                    throw std::runtime_error(std::string(sqlite3_errmsg(db.get())) + "\n" + sql);
                EXPECT_STREQ(tail, "");
                EXPECT_TRUE(sqlite3_stmt_readonly(raw));
                verify_slots(raw, query);
                for (std::size_t i = 0; i < query.parameters.size(); ++i) {
                    const int position = static_cast<int>(i + 1);
                    EXPECT_EQ(bind_sqlite_value(raw, position, query.parameters[i]), SQLITE_OK);
                }
                return statement;
            }

            Ids run(const GeneratedQuery& query)
            {
                SCOPED_TRACE(query.sql);
                auto statement = prepare(query);
                auto* s = statement.get();
                EXPECT_EQ(sqlite3_column_count(s), 2);
                Ids result;
                int rc;
                while ((rc = sqlite3_step(s)) == SQLITE_ROW) {
                    const auto id = sqlite3_column_int64(s, 0);
                    EXPECT_EQ(sqlite3_column_type(s, 0), SQLITE_INTEGER);
                    EXPECT_EQ(sqlite3_column_type(s, 1), SQLITE_INTEGER);
                    EXPECT_GT(id, 0);
                    result.push_back(id);
                }
                EXPECT_EQ(rc, SQLITE_DONE) << sqlite3_errmsg(db.get());
                return result;
            }

            Ids select(Expression filter, DeliveryContext page = history())
            {
                return run(compile(op(logical_and, since(), std::move(filter)), page));
            }

            void check(Expression filter)
            {
                const auto query = compile(op(logical_and, since(), std::move(filter)), history(8, 1));
                EXPECT_EQ(run(query), Ids{1}) << query.sql;
            }

            void reject(GenerationErrorCode code, const auto& action)
            {
                try {
                    action();
                    FAIL() << "Expected generation diagnostic";
                } catch (const GenerationError& error) {
                    EXPECT_EQ(error.code, code) << error.what();
                }
            }
        };


        TEST_F(WeaveQLSql, W42_A_StableOwnedIdentifierStatement)
        {
            seed();
            const auto query = compile(since(), history(8, 1));
            EXPECT_EQ(query, compile(since(), history(8, 1)));
            EXPECT_EQ(query.parameters, (std::vector<Value>{Value{8}, time_at(0), Value{1}}));
            auto stmt = prepare(query);
            auto* s = stmt.get();
            ASSERT_EQ(sqlite3_step(s), SQLITE_ROW);
            ASSERT_EQ(sqlite3_column_count(s), 2);
            EXPECT_STREQ(sqlite3_column_name(s, 0), "ingestion_id");
            EXPECT_STREQ(sqlite3_column_name(s, 1), "utc_ns");
            EXPECT_EQ(sqlite3_column_type(s, 1), SQLITE_INTEGER);
            EXPECT_EQ(sqlite3_column_type(s, 0), SQLITE_INTEGER);
            EXPECT_EQ(sqlite3_column_int64(s, 0), 1);
            EXPECT_EQ(query.sql.find("blob"), query.sql.npos);
            EXPECT_EQ(query.sql.find("message"), query.sql.npos);
            EXPECT_EQ(sqlite3_step(s), SQLITE_DONE);
            auto lookup = prepare({layout::event_lookup(1), {Value{1}}});
            s = lookup.get();
            ASSERT_EQ(sqlite3_step(s), SQLITE_ROW);
            ASSERT_EQ(sqlite3_column_count(s), layout::count);
            for (int i = 0; i < layout::count; ++i)
                EXPECT_STREQ(sqlite3_column_name(s, i), layout::name(i));
            const auto bytes = [s](int i) {
                const auto* data = static_cast<const char*>(sqlite3_column_blob(s, i));
                return std::string(data, sqlite3_column_bytes(s, i));
            };
            EXPECT_EQ(bytes(0), "\x01\x02\x03\x04\x05\x06\x07\x08\x11\x12\x13\x14\x15\x16\x17\x18");
            constexpr std::array numbers{101, 201, 3, 47, 38, 2, 40};
            for (int i = 1; i <= 7; ++i)
                EXPECT_EQ(sqlite3_column_int64(s, i), numbers[i - 1]);
            EXPECT_EQ(bytes(8), "a");
            EXPECT_EQ(bytes(9), "app");
            EXPECT_EQ(sqlite3_column_int(s, 10), 1);
            EXPECT_EQ(sqlite3_column_int(s, 11), 11);
            EXPECT_EQ(sqlite3_column_int(s, 12), 0);
            EXPECT_EQ(bytes(13), "odd");
            EXPECT_EQ(bytes(14), std::string("A\0\xce\xb2_%", 6));
            EXPECT_EQ(bytes(15), "raw");
            EXPECT_EQ(sqlite3_column_type(s, layout::slot(Field::blob)), SQLITE_INTEGER);
            EXPECT_EQ(sqlite3_column_int64(s, layout::slot(Field::blob)), 3);
            check(op(equal, Field::blob, Value{Binary{std::byte{0}, std::byte{1}, std::byte{255}}}));
            EXPECT_EQ(sqlite3_column_int64(s, layout::ingestion), 1);
            EXPECT_EQ(sqlite3_step(s), SQLITE_DONE);
        }


        TEST_F(WeaveQLSql, A_ParametersAndIndependentContexts)
        {
            seed();
            auto make = [&](std::int64_t now) {
                const Program input{.bindings = {{"name with spaces", Value{"it's (fine)?"}}},
                    .query = {op(logical_and, since(), op(equal, Field::message, Variable{"name with spaces"}),
                        op(less_equal, Field::time, Variable{"NOW"}), op(equal, Variable{"NOW"}, time_at(50)),
                        op(is_null, Value{nullptr}), Value{true}, op(greater, Value{1.5}, Value{1}))}};
                return generator.generate(SemanticAnalyzer::analyze(input), QueryContext{Timestamp{now}}, history());
            };
            const auto owned = make(50);
            EXPECT_EQ(owned.sql.find("it's"), owned.sql.npos);
            EXPECT_EQ(owned.sql.find("name with spaces"), owned.sql.npos);
            EXPECT_EQ(owned, make(50));
            EXPECT_EQ(run(owned), Ids{2});
            EXPECT_EQ(owned.sql, make(10).sql);
            EXPECT_TRUE(run(make(10)).empty());
            EXPECT_EQ(run(owned), Ids{2});
            check(op(equal, Field::storage_id, Value{Uuid{0x0102030405060708, 0x1112131415161718}}));
            check(op(equal, Field::blob, Value{Binary{std::byte{}, std::byte{1}, std::byte{255}}}));
            EXPECT_EQ(select(op(logical_and, op(equal, Field::blob, Value{Binary{}}),
                                op(equal, Field::message, Value{""}))), (Ids{3,4,5,6,7,8}));
        }


        TEST_F(WeaveQLSql, A_InvalidCoordinatesLimitsAndInput)
        {
            using enum GenerationErrorCode;
            for (const auto& page : {history(-1), history(8, 0), history(5, 2, -1), history(3, 1, 4),
                    DeliveryContext{IncrementalPage{4, 3}, 1}, DeliveryContext{IncrementalPage{2, 4, 1}, 1},
                    DeliveryContext{IncrementalPage{2, 4, 5}, 1}, DeliveryContext{IncrementalPage{-1, 0}, 1}})
                reject(invalid_delivery, [&] { compile(since(), page); });
            constexpr auto huge = static_cast<std::uint64_t>(high) + 1;
            reject(unrepresentable_limit, [&] { compile(since(), history(8, huge)); });
            reject(unrepresentable_limit, [&] { select(op(exists, subquery({.limit = huge}))); });
            reject(unrepresentable_parameter, [&] { select(op(equal, Value{std::numeric_limits<double>::infinity()}, Value{1})); });
            reject(inconsistent_input, [&] { (void)sqlite.generate({}, QueryContext{Timestamp{}}, history()); });
            Operation large{list, std::vector<Expression>(32767, Value{1})};
            reject(backend_limit, [&] { select(op(in, Field::pid, large)); });
            const auto dynamic = op(list, field_of(subquery({}), Field::pid));
            reject(unsupported_shape, [&] { select(op(in, Field::pid, op(first, dynamic))); });
        }

        TEST_F(WeaveQLSql, B_IntersectionChainsAndNullBounds)
        {
            seed();
            const auto t = Field::time;
            const auto a = time_at(20), b = time_at(50);
            EXPECT_EQ(run(compile(since(50))), (Ids{6,7,8}));
            EXPECT_EQ(run(compile(op(greater, t, b))), (Ids{7,8}));
            EXPECT_EQ(run(compile(op(equal, t, a))), (Ids{4,5}));
            EXPECT_EQ(run(compile(ComparisonChain{{a, t, b}, {less_equal, less}})), (Ids{1,3,4,5}));
            EXPECT_EQ(run(compile(ComparisonChain{{b, t, a}, {greater_equal, greater}})), (Ids{1,3,6}));
            EXPECT_EQ(run(compile(op(logical_and, since(), since(20), op(less_equal, t, b),
                                     op(greater, time_at(40), t)))), (Ids{3,4,5}));
            EXPECT_TRUE(run(compile(op(logical_and, since(50), op(less, t, a)))).empty());
            const auto missing = op(single, op(list, a, b));
            EXPECT_TRUE(run(compile(op(greater, t, missing))).empty());
            EXPECT_TRUE(run(compile(op(logical_and, since(), op(less, t, missing)))).empty());

            Program input{.bindings = {{"start", op(subtract, Variable{"NOW"}, span_of(20))}},
                .query = {op(logical_and, op(greater_equal, t, Variable{"start"}),
                    op(less, t, Variable{"NOW"}), op(equal, op(count, subquery({
                        .predicate = op(less, t, Variable{"NOW"})})), Value{2}))}};
            auto query = generator.generate(SemanticAnalyzer::analyze(input), QueryContext{Timestamp{50}}, history());
            EXPECT_EQ(run(query), (Ids{1,3}));
            EXPECT_EQ(std::count(query.parameters.begin(), query.parameters.end(), time_at(50)), 1);
        }


        TEST_F(WeaveQLSql, B_ExactNanosecondsAndOverflow)
        {
            seed();
            append(9, low);
            append(10, high);
            const auto all = history(10);
            EXPECT_EQ(run(compile(op(equal, Field::time, time_at(low)), all)), Ids{9});
            EXPECT_EQ(run(compile(op(greater, Field::time, time_at(high - 1)), all)), Ids{10});
            EXPECT_TRUE(run(compile(op(greater, Field::time, time_at(high)), all)).empty());
            EXPECT_TRUE(run(compile(op(logical_and, since(low), op(less, Field::time, time_at(low))), all)).empty());
            EXPECT_TRUE(run(compile(op(greater_equal, Field::time, op(add, time_at(high), span_of(1))), all)).empty());
            check(op(equal, op(add, span_of(1), time_at(high - 1)), time_at(high)));
            check(op(equal, op(subtract, time_at(low + 1), span_of(1)), time_at(low)));
            check(op(equal, op(subtract, time_at(high), time_at(high - 1)), span_of(1)));
            check(op(equal, op(divide, span_of(3), span_of(2)), Value{1.5}));
            check(op(equal, op(add, op(multiply, Value{2}, span_of(3)), span_of(1)), span_of(7)));
            check(op(equal, op(subtract, span_of(3), span_of(7)), op(negate, span_of(4))));
            for (const auto& expr : {op(negate, span_of(low)), op(subtract, time_at(low), span_of(1)),
                    op(subtract, time_at(high), time_at(low)), op(multiply, span_of(high), Value{2}),
                    op(add, span_of(high), span_of(1)), op(divide, span_of(1), span_of(0)),
                    op(add, time_at(2), op(single, op(list, span_of(1), span_of(2))))})
                check(op(is_null, expr));
        }


        TEST_F(WeaveQLSql, C_NumericOperationsAndThreeValuedLogic)
        {
            seed();
            check(op(equal, op(add, Value{2}, op(multiply, Value{3}, Value{-2})), Value{-4}));
            check(op(equal, op(divide, Value{3}, Value{2}), Value{1.5}));
            check(op(equal, op(modulo, Value{-5}, Value{3}), Value{-2}));
            check(op(equal, op(negate, Value{7}), Value{-7}));
            check(op(equal, op(Opcode::abs, Value{-3}), Value{3}));
            check(op(equal, op(Opcode::floor, Value{-1.2}), Value{-2.0}));
            check(op(equal, op(Opcode::ceil, Value{-1.2}), Value{-1.0}));
            check(op(equal, op(Opcode::round, Value{-1.25}, Value{1}), Value{-1.3}));
            check(op(equal, op(Opcode::round, Value{high}), Value{high}));
            check(op(equal, op(Opcode::round, Value{1.75}, Value{-2}), Value{2.0}));
            check(op(equal, op(Opcode::floor, Value{high}), Value{high}));
            check(op(equal, op(Opcode::ceil, Value{low}), Value{low}));
            check(op(is_null, op(logical_and, Value{true},
                                 ComparisonChain{{Value{1}, Value{nullptr}, Value{3}}, {less, less}})));
            for (const auto code : {Opcode::floor, Opcode::ceil, Opcode::sqrt, Opcode::abs})
                check(op(is_null, op(code, op(divide, Value{1}, Value{0}))));
            check(op(equal, op(Opcode::sqrt, Value{9}), Value{3.0}));
            check(op(equal, op(power, Value{2}, Value{3}), Value{8.0}));
            for (const auto& expr : {op(divide, Value{1}, Value{0}), op(modulo, Value{1}, Value{0}),
                     op(Opcode::abs, Value{low}), op(negate, Value{low}), op(add, Value{high}, Value{1}),
                     op(Opcode::sqrt, Value{-1}), op(power, Value{-2}, Value{0.5}),
                     op(multiply, Value{1e300}, Value{1e300}), op(logical_not, Value{nullptr}),
                     op(logical_or, Value{false}, Value{nullptr}), op(logical_and, Value{true}, Value{nullptr})})
                check(op(is_null, expr));
            check(op(logical_or, Value{true}, Value{nullptr}));
            check(op(logical_not, op(logical_and, Value{false}, Value{nullptr})));
            check(op(is_not_null, op(divide, Value{1}, Value{2})));
            check(op(not_equal, Value{2}, Value{3}));
            const auto mid = op(add, Field::pid, Value{1});
            EXPECT_EQ(select(ComparisonChain{{Value{1}, mid, Value{3}}, {less, less}}), (Ids{1,2,5,8}));
            EXPECT_EQ(select(ComparisonChain{{NamedConstant{"fatal"}, Field::severity, NamedConstant{"error"}},
                                              {greater_equal, greater_equal}}), (Ids{5,6,7}));
            EXPECT_EQ(select(op(greater_equal, Field::severity, NamedConstant{"error"})), (Ids{5,6,7,8}));
        }


        TEST_F(WeaveQLSql, C_TextBinaryPatternsAndEmbeddedZeros)
        {
            seed();
            const Value beta = std::string("\xce\xb2");
            check(op(equal, op(length, Field::message), Value{5}));
            check(op(equal, op(length, Field::blob), Value{3}));
            check(op(equal, op(substring, Field::message, Value{3}, Value{1}), beta));
            check(op(equal, op(substring, Field::message, Value{4}), Value{"_%"}));
            check(op(equal, op(substring, Field::message, Value{0}), Value{""}));
            check(op(equal, op(substring, Field::message, Value{1}, Value{-1}), Value{""}));
            check(op(equal, op(concat, Value{"A"}, Value{std::string(1, '\0')}, beta, Value{"_%"}), Field::message));
            check(op(equal, op(upper, op(trim, Value{" test "})), Value{"TEST"}));
            check(op(equal, op(lower, Value{"Az"}), Value{"az"}));
            check(op(equal, op(upper, beta), beta));
            check(op(less, Value{"Z"}, Value{"a"}));
            check(op(less, Value{Binary{std::byte{0}}}, Field::blob));
            check(op(contains, Field::message, Value{"_%"}));
            check(op(starts_with, Field::message, Value{std::string("A\0", 2)}));
            check(op(ends_with, Field::message, Value{"_%"}));
            check(op(ends_with, Field::message, Value{""}));
            check(op(like, Field::message, Value{"A__%"}));
            check(op(like, Field::message, Value{"A____"}));
            check(op(logical_not, op(like, Field::message, Value{"a%"})));
            check(op(logical_not, op(contains, Value{"abc"}, Value{"%"})));
            check(op(is_null, op(like, Value{nullptr}, Value{"%"})));
            check(op(is_null, op(substring, Value{"abc"}, Value{nullptr})));
            check(op(is_null, op(length, Value{nullptr})));
            check(op(is_null, op(ends_with, Value{nullptr}, Value{""})));
            check(op(like, Value{"abbbcz"}, Value{"a%bc_"}));
            check(op(logical_not, op(like, Value{"abbbcz"}, Value{"a%bd_"})));
            check(op(equal, op(substring, Value{""}, Value{1}), Value{""}));
        }

        TEST_F(WeaveQLSql, D_ExplicitListsEmptyNullAndDuplicates)
        {
            seed();
            const auto values = op(list, Value{3}, Value{nullptr}, Value{1}, Value{3});
            check(op(equal, op(length, values), Value{4}));
            check(op(equal, op(count, values), Value{4}));
            check(op(equal, op(sum, values), Value{7}));
            check(op(equal, op(avg, op(list, Value{4}, Value{1.0})), Value{2.5}));
            check(op(equal, op(min, values), Value{1}));
            check(op(equal, op(max, values), Value{3}));
            check(op(equal, op(first, values), Value{3}));
            check(op(equal, op(last, op(list, Field::pid, Value{2})), Value{2}));
            check(op(equal, op(single, op(list, Value{9})), Value{9}));
            check(op(is_null, op(single, op(list, Value{1}, Value{1}))));
            check(op(is_null, op(single, op(list))));
            check(op(is_null, op(first, op(list, Value{nullptr}, Value{2}))));
            check(op(is_null, op(last, op(list, Value{2}, Value{nullptr}))));
            check(op(logical_not, op(exists, op(list))));
            check(op(exists, op(list, Value{nullptr})));
            check(op(in, Value{1}, values));
            check(op(not_in, Value{nullptr}, op(list)));
            check(op(is_null, op(not_in, Value{4}, values)));
            check(op(is_null, op(in, Value{2}, values)));
            check(op(in, op(tuple, Field::pid, Field::hostname),
                     op(list, op(tuple, Value{1}, Value{"a"}), op(tuple, Value{2}, Value{"b"}))));
            check(op(not_in, op(tuple, Field::pid, Field::hostname), op(list)));
            check(op(less, op(tuple, Value{1}, Value{4}), op(tuple, Value{2}, Value{0})));
            check(op(equal, op(min, op(list, op(tuple, Value{2}, Value{0}), op(tuple, Value{1}, Value{4}))),
                     op(tuple, Value{1}, Value{4})));
        }


        TEST_F(WeaveQLSql, D_CompositePresenceAndNestedListPositions)
        {
            seed();
            const auto pair = op(tuple, Value{nullptr}, Value{nullptr});
            const auto pairs = op(list, Value{nullptr}, pair);
            check(op(is_null, op(first, pairs)));
            check(op(is_not_null, op(last, pairs)));
            check(op(is_not_null, op(min, pairs)));
            check(op(is_null, op(single, pairs)));
            const auto lists = op(list, op(list), op(list, Value{1}, Value{2}));
            check(op(equal, op(length, lists), Value{2}));
            check(op(equal, op(count, op(first, lists)), Value{0}));
            check(op(in, Field::pid, op(last, lists)));
            check(op(is_null, op(length, op(single, lists))));
            check(op(equal, op(count, op(add, field_of(subquery({}), Field::pid), Value{2})), Value{8}));
            check(op(equal, op(first, op(length, op(list, field_of(subquery({}), Field::pid)))), Value{1}));
        }


        TEST_F(WeaveQLSql, D_OrderAndLimitPrecedeDerivationAndReduction)
        {
            seed();
            const auto all = subquery({});
            const auto events = subquery({.order_by = {{Field::time}, {Field::severity, desc}}, .limit = 3});
            const auto tied = subquery({.order_by = {{Field::time}}, .limit = 2});
            const auto empty = subquery({.limit = 0});
            const auto one = subquery({.predicate = op(equal, Field::severity, NamedConstant{"error"})});
            check(op(equal, op(count, all), Value{8}));
            check(op(equal, op(count, events), Value{3}));
            check(op(equal, op(count, empty), Value{0}));
            check(op(logical_not, op(exists, empty)));
            check(op(exists, events));
            check(op(equal, field_of(op(first, events), Field::counter), Value{102}));
            check(op(equal, field_of(op(last, tied), Field::counter), Value{104}));
            check(op(equal, op(last, field_of(events, Field::counter)), Value{104}));
            check(op(equal, op(first, field_of(all, Field::counter)), Value{101}));
            check(op(equal, op(last, field_of(all, Field::counter)), Value{108}));
            check(op(equal, field_of(op(single, one), Field::pid), Value{1}));
            check(op(is_null, field_of(op(single, events), Field::pid)));
            check(op(is_null, field_of(op(first, empty), Field::tag)));
            check(op(is_null, op(single, empty)));
            check(op(is_null, op(single, events)));
            for (const auto code : {sum, avg, min, max, first, last, single})
                check(op(is_null, op(code, field_of(empty, Field::pid))));
            check(op(equal, op(sum, field_of(all, Field::pid)), Value{13}));
            check(op(equal, op(avg, field_of(all, Field::pid)), Value{1.625}));
            check(op(equal, op(min, field_of(all, Field::severity)), NamedConstant{"trace"}));
            check(op(equal, op(max, field_of(all, Field::severity)), NamedConstant{"system"}));
            check(op(equal, op(max, field_of(all, Field::time)), time_at(70)));
            check(op(equal, op(min, field_of(all, Field::monotonic_ns)), span_of(2)));
            EXPECT_EQ(select(op(in, Field::counter, field_of(events, Field::counter))), (Ids{2,4,5}));
            EXPECT_EQ(select(op(in, Field::pid, field_of(one, Field::pid))), (Ids{1,2,5,8}));
            EXPECT_EQ(select(op(in, Field::pid, field_of(empty, Field::pid))), Ids{});
        }


        TEST_F(WeaveQLSql, D_AlignmentIndependentMembershipAndNestedBindings)
        {
            seed();
            const auto base = subquery({.predicate = op(in, Field::counter, op(list, Value{101}, Value{104}))});
            const auto key = op(tuple, Field::hostname, Field::pid);
            const auto projected = op(tuple, field_of(Variable{"alias"}, Field::hostname),
                                            field_of(Variable{"base"}, Field::pid));
            const auto selected = op(in, key, projected);
            const auto nested = subquery({.predicate = selected});
            const Program input{.bindings = {
                {"alias", Variable{"base"}}, {"base", base}, {"pairs", projected},
                {"selected", nested}, {"delta", op(subtract, field_of(Variable{"base"}, Field::received_ns),
                                                    field_of(Variable{"alias"}, Field::time))}},
                .query = {op(logical_and, since(), op(in, key, Variable{"pairs"}),
                            op(equal, op(count, Variable{"selected"}), Value{3}),
                            op(equal, op(max, Variable{"delta"}), span_of(7)))}};
            const auto query = sqlite.generate(SemanticAnalyzer::analyze(input), QueryContext{Timestamp{}}, history());
            EXPECT_EQ(run(query), (Ids{1,4,5}));
            const auto probe = field_of(subquery({}), Field::pid);
            const auto other = field_of(subquery({.limit = 1}), Field::pid);
            check(op(equal, op(first, op(in, probe, other)), Value{true}));
            const auto aligned = op(add, field_of(base, Field::pid), field_of(base, Field::tid));
            check(op(equal, op(last, aligned), Value{16}));
            check(op(equal, op(first, ComparisonChain{{Value{0}, aligned, Value{14}}, {less, less}}), Value{true}));
            const auto mixed = ComparisonChain{{time_at(20), Field::time, op(max, field_of(base, Field::time))},
                                                {less_equal, less}};
            EXPECT_EQ(run(compile(mixed)), (Ids{3,4,5}));
        }


        TEST_F(WeaveQLSql, E_HistoricalPagesKeepHorizonTimeAndStrictPositions)
        {
            EXPECT_TRUE(run(compile(since(), history(0))).empty());
            seed();
            const auto p = SemanticAnalyzer::analyze({.query = {op(logical_and, since(),
                op(less_equal, Field::time, Variable{"NOW"}),
                op(equal, op(max, field_of(subquery({}), Field::counter)), Value{108}))}});
            const auto page = [&](DeliveryContext delivery) {
                return run(sqlite.generate(p, QueryContext{Timestamp{70}}, delivery));
            };
            EXPECT_EQ(page(history(8, 2)), (Ids{1,2}));
            append(9, 35);
            EXPECT_EQ(page(history(8, 2, 2)), (Ids{3,4}));
            EXPECT_EQ(page(history(8, 2, 4)), (Ids{5,6}));
            EXPECT_EQ(page(history(8, 2, {}, desc)), (Ids{8,7}));
            EXPECT_EQ(page(history(8, 2, 7, desc)), (Ids{6,5}));
            EXPECT_EQ(page(history(8, 1, 5, desc)), Ids{4});
            EXPECT_EQ(page(history(8, 1, 5)), Ids{6});
            EXPECT_TRUE(page(history(8, 1, 8)).empty());
            EXPECT_EQ(run(compile(since(), history(9, 1, 8))), Ids{9});
            daemon::Sql(file).exec("DELETE FROM events WHERE ingestion_id IN (3,4,6)");
            EXPECT_EQ(run(compile(since(), history(8, 2, 2))), (Ids{5,7}));
            EXPECT_EQ(run(compile(since(), history(8, 2, 7, desc))), (Ids{5,2}));
            EXPECT_EQ(select(op(equal, Field::tag, Value{"odd"}), history(8, 2, 1)), (Ids{5,7}));
        }


        TEST_F(WeaveQLSql, F_IntervalsSeeOlderHistoryWithoutReplayingDeliveredRows)
        {
            const auto interval = [](std::int64_t l, std::int64_t u, std::optional<std::int64_t> c = {}) {
                return DeliveryContext{IncrementalPage{l, u, c}, 2};
            };
            EXPECT_TRUE(run(compile(since(), history(0))).empty());
            seed();
            EXPECT_EQ(run(compile(since(), interval(0, 1))), Ids{1});
            EXPECT_EQ(run(compile(since(), history(4))), (Ids{1,2,3,4}));
            EXPECT_TRUE(run(compile(since(), interval(4, 4))).empty());
            EXPECT_TRUE(run(compile(since(80), interval(4, 8))).empty());
            const auto older = subquery({.predicate = op(equal, Field::counter, Value{101})});
            const auto matches = op(in, Field::pid, field_of(older, Field::pid));
            EXPECT_EQ(select(matches, interval(4, 8)), (Ids{5,8}));
            EXPECT_EQ(run(compile(since(), interval(4, 8))), (Ids{5,6}));
            append(9, 1);
            EXPECT_EQ(run(compile(since(), interval(4, 8, 6))), (Ids{7,8}));
            EXPECT_TRUE(run(compile(since(), interval(4, 8, 8))).empty());
            EXPECT_EQ(run(compile(since(), history(4, 2, 2))), (Ids{3,4}));
            const auto changed = op(equal, op(min, field_of(subquery({}), Field::time)), time_at(1));
            EXPECT_TRUE(select(changed, interval(4, 8, 6)).empty());
            EXPECT_EQ(select(changed, interval(8, 9)), Ids{9});
            daemon::Sql(file).exec("DELETE FROM events WHERE ingestion_id IN (6,7)");
            EXPECT_EQ(run(compile(since(), interval(4, 8, 5))), Ids{8});
            append(high - 1, 42);
            append(high, 42);
            EXPECT_EQ(run(compile(since(), interval(high - 2, high))), (Ids{high - 1, high}));
            EXPECT_EQ(run(compile(since(), interval(high - 2, high, high - 1))), Ids{high});
        }


        TEST_F(WeaveQLSql, G_NavigationInheritsPrimaryBindingsAndHistory)
        {
            seed();
            const Program program{.bindings = {{"threshold", NamedConstant{"error"}},
                {"all", subquery({})}}, .query = {op(logical_and, since(),
                    op(equal, op(count, Variable{"all"}), Value{8}), op(equal, Field::process, Value{"app"}))}};
            const auto errors = op(greater_equal, Field::severity, Variable{"threshold"});
            const auto search = SemanticAnalyzer::analyze_search(program, errors);
            const QueryContext now{Timestamp{75}};
            const auto find = [&](Expression condition, std::int64_t after) {
                const auto s = SemanticAnalyzer::analyze_search(program, condition);
                return run(sqlite.generate(s, now, history(8, 1, after)));
            };
            append(9, 15);
            EXPECT_EQ(find(errors, 1), Ids{5});
            EXPECT_EQ(run(sqlite.generate(search, now, history(8, 1, 7, desc))), Ids{6});
            EXPECT_EQ(find(op(logical_and, op(equal, Field::process, Value{"app"}),
                              op(equal, Field::tag, Value{"even"})), 2), Ids{4});
            EXPECT_EQ(find(op(logical_and, errors, op(less, Field::time, Variable{"NOW"}), since(55)), 4), Ids{7});
            EXPECT_EQ(find(op(in, Field::pid, field_of(subquery({.limit = 1}), Field::pid)), 2), Ids{5});
            EXPECT_TRUE(find(errors, 8).empty());
            EXPECT_EQ(run(sqlite.generate(search.program(), now, history(8, 3, 3))), (Ids{4,5,6}));
            EXPECT_THROW((void)SemanticAnalyzer::analyze_search(program, Field::pid), SemanticError);
            EXPECT_THROW((void)SemanticAnalyzer::analyze_search(program, subquery({})), SemanticError);
            EXPECT_THROW((void)SemanticAnalyzer::analyze_search({.query = {Value{true}}}, since()), SemanticError);
        }


        TEST_F(WeaveQLSql, W21_A_RecursiveTruth)
        {
            seed();
            const auto pair = op(tuple, Value{1}, Value{2});
            const auto a = op(tuple, pair, Value{5}, Value{nullptr});
            const auto b = op(tuple, Value{nullptr}, Value{5}, op(tuple, Value{7}, Value{8}));
            RecordProperty("equality_sql", compile(op(logical_and, since(), op(equal, a, b))).sql);
            for (const auto code : {equal, not_equal, in, not_in}) {
                const bool membership = code == in || code == not_in;
                truth(op(code, a, membership ? op(list, b) : b), {});
                truth(op(code, b, membership ? op(list, a) : a), {});
            }
        }

        TEST_F(WeaveQLSql, W21_A_NestedWidth)
        {
            seed();
            const auto a = op(tuple, op(tuple, Value{1}, Value{2}), Value{3});
            const auto b = op(tuple, Value{nullptr}, Value{3});
            const auto c = op(tuple, Value{nullptr}, Value{4});
            truth(op(equal, a, b), {});
            truth(op(equal, b, a), {});
            truth(op(equal, a, c), false);
            truth(op(not_equal, a, c), true);
        }

        TEST_F(WeaveQLSql, W21_B_NestedMembership)
        {
            seed();
            const auto a = op(tuple, op(tuple, Value{1}, Value{2}), Value{3});
            const auto b = op(tuple, Value{nullptr}, Value{3});
            truth(op(in, a, op(list, b)), {});
            truth(op(not_in, b, op(list, a)), {});
            truth(op(in, a, op(list, b, Value{nullptr}, a, a)), true);
            truth(op(in, b, op(list)), false);
            truth(op(not_in, a, op(list, op(tuple, Value{nullptr}, Value{4}))), true);
        }

        TEST_F(WeaveQLSql, W21_C_NestedExtrema)
        {
            seed();
            const auto a = op(tuple, op(tuple, Value{1}, Value{2}), Value{7});
            const auto b = op(tuple, Value{nullptr}, Value{4});
            const auto entries = op(list, Value{nullptr}, a, b);
            truth(op(equal, op(max, entries), a), true);
            truth(op(equal, op(min, entries), a), false);
            truth(op(in, op(last, entries), op(list, a)), false);
            truth(op(is_null, op(first, entries)), true);
            truth(op(is_not_null, op(last, entries)), true);
        }

        TEST_F(WeaveQLSql, W21_A_TypesAndOrdering)
        {
            seed();
            const auto a = op(tuple, Value{1}, Value{2});
            const auto b = op(tuple, Value{1}, Value{3});
            truth(op(equal, a, a), true);
            truth(op(equal, a, b), false);
            truth(op(equal, op(tuple), op(tuple)), true);
            truth(op(equal, op(tuple), Value{nullptr}), {});
            const auto nested = op(tuple, op(tuple, a), Value{"x"}, Value{Binary{std::byte{3}}});
            const auto next = op(tuple, op(tuple, b), Value{"x"}, Value{Binary{std::byte{3}}});
            truth(op(equal, nested, nested), true);
            truth(op(not_equal, nested, next), true);
            truth(op(less, nested, next), true);
            truth(op(greater, next, nested), true);
            const auto before = op(tuple, Value{1}, Value{nullptr});
            const auto middle = op(tuple, Value{2}, a);
            const auto after = op(tuple, Value{3}, Value{nullptr});
            truth(ComparisonChain{{before, middle, after}, {less, less_equal}}, true);
            truth(ComparisonChain{{after, middle, before}, {greater_equal, greater}}, true);
            truth(ComparisonChain{{before, op(tuple, Value{1}, a), after}, {less, less}}, {});
            // The middle NULL is a pair on one edge and a scalar on the other.
            truth(ComparisonChain{{middle, after, op(tuple, Value{4}, Value{"end"})}, {less, less}}, true);
            truth(op(less, op(tuple, Value{nullptr}, Value{3}), op(tuple, a, Value{4})), {});
            const auto exact = op(tuple, op(tuple, time_at(high), span_of(low)), NamedConstant{"error"});
            const auto smaller = op(tuple, op(tuple, time_at(high - 1), span_of(low)), NamedConstant{"error"});
            truth(op(greater, exact, smaller), true);
            truth(op(in, exact, op(list, smaller, exact)), true);
            const auto integer = op(tuple, op(tuple, Value{high}));
            const auto real = op(tuple, op(tuple, Value{0x1p63}));
            // INT64_MAX is one less than the nearest double, 2^63.
            truth(op(equal, integer, real), false);
            truth(op(in, real, op(list, integer)), false);
            truth(op(equal, op(first, op(list, integer, real)), real), false);
            EXPECT_THROW(select(op(equal, nested, op(tuple, Value{3}, Value{"x"}, Value{nullptr}))), SemanticError);
        }

        TEST_F(WeaveQLSql, W21_B_AlignedAndCorrelatedCandidates)
        {
            seed();
            const auto limited = subquery({.limit = 2});
            const auto key = op(tuple, op(tuple, Field::pid, Field::hostname), Value{4.0});
            const auto projected = op(tuple, op(tuple, field_of(limited, Field::pid),
                                               field_of(limited, Field::hostname)), Value{4});
            const Program input{.bindings = {{"keys", projected}, {"alias", Variable{"keys"}}},
                .query = {op(logical_and, since(), op(in, key, Variable{"keys"}), op(in, key, Variable{"alias"}))}};
            EXPECT_EQ(run(generator.generate(SemanticAnalyzer::analyze(input), QueryContext{Timestamp{}}, history())),
                      (Ids{1,2,5,8}));
            const auto missing = op(tuple, Value{nullptr}, Value{4});
            const auto candidates = op(list, missing, op(tuple, op(tuple, Value{1}, Field::hostname), Value{4}));
            EXPECT_EQ(select(op(in, key, candidates)), (Ids{1,2,5,8}));
            EXPECT_EQ(select(op(is_null, op(in, key, candidates))), (Ids{3,4,6,7}));
            truth(op(in, missing, projected), {});
            truth(op(in, op(tuple, Value{nullptr}, Value{5}), projected), false);
            truth(op(in, op(tuple), op(list, op(tuple))), true);
            truth(op(in, Value{nullptr}, op(list, missing)), {});
            const auto x = op(tuple, Value{1}, Value{2});
            const auto y = op(tuple, Value{3}, Value{4});
            const auto both = op(tuple, x, y);
            const auto partial = op(list, op(tuple, x, Value{nullptr}), op(tuple, Value{nullptr}, y));
            truth(op(in, both, partial), {});
            truth(op(not_in, both, partial), {});
            EXPECT_THROW(select(op(in, key, op(tuple, field_of(limited, Field::pid),
                                                field_of(subquery({}), Field::hostname)))), SemanticError);
        }

        TEST_F(WeaveQLSql, W21_C_PresenceAndAliases)
        {
            seed();
            const auto pair = op(tuple, Value{nullptr}, Value{nullptr});
            const auto absent = op(first, op(list, Value{nullptr}, pair));
            const auto present = op(single, op(list, pair));
            truth(op(is_null, absent), true);
            truth(op(is_not_null, present), true);
            truth(op(is_null, op(tuple, absent)), false);
            truth(op(is_null, op(single, op(list, absent))), true);
            truth(op(is_null, op(single, op(list, present, absent))), true);
            truth(op(is_not_null, op(min, op(list, absent, present))), true);
            truth(op(is_not_null, op(max, op(list, present, absent))), true);
            truth(op(is_null, op(max, op(list, absent))), true);
            truth(op(equal, absent, present), {});
            const auto a = op(tuple, Value{nullptr}, Value{8});
            const auto b = op(tuple, pair, Value{1});
            // The absent inner tuple sorts before a present pair of NULLs.
            truth(op(equal, op(min, op(list, b, a)), b), false);
            truth(op(equal, op(max, op(list, b, a)), a), false);
            const Program program{.bindings = {{"pair", present}, {"alias", Variable{"pair"}},
                {"outer", op(list, absent, Variable{"alias"})}, {"copy", Variable{"outer"}}},
                .query = {op(logical_and, since(), op(is_null, op(first, Variable{"copy"})),
                            op(is_not_null, op(last, Variable{"copy"})))}};
            EXPECT_EQ(run(generator.generate(SemanticAnalyzer::analyze(program), QueryContext{Timestamp{}}, history(8, 1))), Ids{1});
        }

        TEST_F(WeaveQLSql, W21_C_MissingListRetainsElementShape)
        {
            seed();
            const auto pair = op(tuple, Value{1}, Value{2});
            const auto candidates = op(list, pair);
            const auto missing = op(single, op(list, candidates, candidates));
            truth(op(equal, op(first, missing), pair), {});
            truth(op(is_null, op(min, missing)), true);
            truth(op(in, op(last, missing), candidates), {});
            const auto records = op(list, op(first, subquery({})));
            const auto none = op(single, op(list, records, records));
            truth(op(is_null, field_of(op(first, none), Field::time)), true);
        }

        TEST_F(WeaveQLSql, W21_C_AlignedExtremaKeepWholeRows)
        {
            seed();
            const auto events = subquery({});
            const auto fields = op(tuple, field_of(events, Field::time), field_of(events, Field::counter));
            truth(op(equal, op(min, fields), op(tuple, time_at(10), Value{102})), true);
            truth(op(equal, op(max, fields), op(tuple, time_at(70), Value{107})), true);
            truth(op(is_not_null, op(first, op(list, op(first, events), Value{nullptr}))), true);
            truth(op(is_null, field_of(op(last, op(list, op(first, events), Value{nullptr})), Field::pid)), true);
        }

        TEST_F(WeaveQLSql, W21_E_SharedClockAndParameterOwnership)
        {
            seed();
            const auto q = subquery({.predicate = op(less_equal, Field::time, Variable{"NOW"}), .limit = 2});
            const Program input{.bindings = {{"bound", op(subtract, Variable{"NOW"}, span_of(50))},
                {"pid", field_of(op(first, q), Field::pid)}},
                .query = {op(logical_and, op(greater_equal, Field::time, Variable{"bound"}),
                          op(less, Variable{"bound"}, Field::time), op(less_equal, Field::time, Variable{"NOW"}),
                          op(equal, Field::pid, Variable{"pid"}), op(equal, Variable{"pid"}, Value{1}))}};
            const auto search = SemanticAnalyzer::analyze_search(input, op(logical_and,
                op(equal, Field::tag, Value{"odd"}), op(less, Field::time, Variable{"NOW"}),
                op(in, Field::pid, field_of(subquery({.limit = 1}), Field::pid))));
            const QueryContext now{Timestamp{50}};
            const auto query = generator.generate(search, now, history());
            EXPECT_EQ(query, generator.generate(search, now, history()));
            EXPECT_EQ(std::count(query.parameters.begin(), query.parameters.end(), time_at(50)), 1);
            auto copy = query;
            const auto moved = std::move(copy);
            EXPECT_EQ(query, moved);
            append(9, 15);
            EXPECT_EQ(run(moved), (Ids{1,5}));
            EXPECT_EQ(run(query), (Ids{1,5}));
            EXPECT_EQ(run(generator.generate(search, now, history(8, 1, 6, desc))), Ids{5});
            EXPECT_EQ(run(generator.generate(search.program(), now, history())), (Ids{1,2,5}));
        }

        template<class Generator>
        concept AcceptsSeparatePredicate = requires(const Generator& g, const AnalyzedProgram& p,
                                                    const QueryContext& c, const DeliveryContext& d,
                                                    const AnalyzedExpression* e) {
            g.generate(p, c, d, e);
        };

        static_assert(!AcceptsSeparatePredicate<SqlGenerator> && !AcceptsSeparatePredicate<SQLiteGenerator>);

        TEST_F(WeaveQLSql, W21_D_SearchIdentities)
        {
            seed();
            const auto one = subquery({.predicate = op(equal, Field::counter, Value{101})});
            const Program primary{.query = {op(logical_and, since(), op(exists, one))}};
            const auto two = subquery({.predicate = op(equal, Field::counter, Value{102})});
            const auto filter = op(in, Field::counter, field_of(two, Field::counter));
            const auto independent = SemanticAnalyzer::analyze_search({.query = {since()}}, filter);
            const auto paired = SemanticAnalyzer::analyze_search(primary, filter);
            const QueryContext now{Timestamp{50}};
            static_assert(!std::is_constructible_v<AnalyzedSearch, AnalyzedProgram, AnalyzedExpression>);
            EXPECT_EQ(run(generator.generate(paired, now, history())), Ids{2});
            EXPECT_EQ(run(generator.generate(independent, now, history())), Ids{2});
            const auto other = SemanticAnalyzer::analyze_search(primary,
                op(in, Field::counter, field_of(one, Field::counter)));
            EXPECT_EQ(run(generator.generate(other, now, history())), Ids{1});
            EXPECT_EQ(run(generator.generate(paired, now, history(8, 1, 3, desc))), Ids{2});
            EXPECT_EQ(run(generator.generate(paired.program(), now, history(8, 3))), (Ids{1,2,3}));
        }

        TEST_F(WeaveQLSql, W21_E_PresenceParameters)
        {
            seed();
            const auto ids = field_of(subquery({}), Field::pid);
            const auto pairs = op(tuple, ids, Value{4});
            const auto query = compile(op(logical_and, since(), op(is_null, op(first, pairs))));
            RecordProperty("presence_sql", query.sql);
            EXPECT_TRUE(run(query).empty());
            EXPECT_EQ(query.parameters.size(), 3u);
            check(op(is_not_null, op(last, op(tuple, pairs, Value{42}))));
            check(op(is_null, op(single, pairs)));
            check(op(equal, op(count, pairs), Value{8}));
            check(op(exists, pairs));
        }

        TEST_F(WeaveQLSql, W21_F_Plans)
        {
            seed();
            const QueryContext now{Timestamp{50}};
            for (const auto code : {first, last}) {
                const auto events = subquery({.predicate = op(greater_equal, Field::severity, NamedConstant{"error"}),
                                              .order_by = {{Field::time}}});
                const Program input{.bindings = {{"hit", op(code, events)}}, .query = {op(logical_and,
                    since(), op(equal, Field::pid, field_of(Variable{"hit"}, Field::pid)),
                    op(equal, Field::hostname, field_of(Variable{"hit"}, Field::hostname)))}};
                const auto q = generator.generate(SemanticAnalyzer::analyze(input), now, history());
                inspect(code == first ? "first" : "last", q, code == first ? Ids{1,5} : Ids{3,7}, false);
            }
            const auto repeated = op(logical_and, since(20), since(20), op(less, Field::time, time_at(50)));
            inspect("repeated", compile(repeated, history(8, 3, 1)), {3,4,5});
            inspect("incremental", compile(repeated, {IncrementalPage{1, 8, 3}, 2}), {4,5});
            for (const int size : {16, 500, 501, 750}) {
                Operation candidates{list, std::vector<Expression>(size - 1, Value{0})};
                candidates.operands.emplace_back(Value{3});
                const auto q = compile(op(logical_and, since(), op(in, Field::pid, candidates)));
                inspect("list" + std::to_string(size), q, {6}, false);
                check(op(equal, op(last, candidates), Value{3}));
            }
        }

        constexpr std::int64_t odd_integer = 9007199254740993LL;
        constexpr double two53 = 0x1p53;

        TEST_F(WeaveQLSql, W22_F_ReportedInconsistency)
        {
            seed();
            const Value a{odd_integer}, b{two53};
            const auto verify = [&](const char* name, const Expression& expression) {
                SCOPED_TRACE(name);
                const auto q = compile(op(logical_and, since(), expression));
                RecordProperty(name, q.sql);
                RecordProperty(std::string(name) + "_matches", static_cast<int>(run(q).size()));
                truth(expression, false);
            };
            RecordProperty("sqlite_version", sqlite3_libversion());
            verify("scalar", op(equal, a, b));
            verify("tuple", op(equal, op(tuple, a), op(tuple, b)));
            verify("membership", op(in, a, op(list, b)));
            verify("reverse", op(in, b, op(list, a)));
            verify("mixed", op(in, b, op(list, a, Value{1.5})));
            verify("selected", op(equal, op(first, op(list, a, b)), b));
        }

        TEST_F(WeaveQLSql, W22_A_F_RepresentedValues)
        {
            seed();
            struct Pair {
                std::int64_t integer;
                double real;
                int relation; // -1, 0, 1 for less, equal, greater.
            };
            constexpr double end = 0x1p63;
            const Pair cases[]{
                {0, 0.0, 0}, {0, -0.0, 0}, {1, 1.0, 0}, {-1, -1.0, 0},
                {1, 1.5, -1}, {-1, -1.5, 1}, {0, -0.25, 1}, {0, 0.25, -1},
                {2147483647LL, 0x1p31, -1}, {-2147483648LL, -0x1p31, 0},
                {4294967296LL, 0x1p32, 0}, {-4294967297LL, -0x1p32, -1},
                {4503599627370496LL, 0x1p52, 0}, {-4503599627370495LL, -0x1p52, 1},
                {9007199254740991LL, two53, -1}, {9007199254740992LL, two53, 0},
                {odd_integer, two53, 1}, {9007199254740994LL, two53, 1}, {9007199254740995LL, two53, 1},
                {9007199254740991LL, std::nextafter(two53, 0.0), 0},
                {9007199254740991LL, std::nextafter(two53, end), -1},
                {9007199254740992LL, std::nextafter(two53, end), -1},
                {odd_integer, std::nextafter(two53, end), -1},
                {9007199254740994LL, std::nextafter(two53, end), 0},
                {9007199254740995LL, std::nextafter(two53, end), 1},
                {-odd_integer, -two53, -1}, {-odd_integer, std::nextafter(-two53, -end), 1},
                {18014398509481983LL, 0x1p54, -1}, {-18014398509481985LL, -0x1p54, -1},
                {low, std::nextafter(-end, -0x1p64), 1}, {low, -end, 0},
                {low + 1, -end, 1}, {low, std::nextafter(-end, 0.0), -1},
                {low + 1024, std::nextafter(-end, 0.0), 0},
                {high - 1023, std::nextafter(end, 0.0), 0},
                {high, std::nextafter(end, 0.0), 1}, {high, end, -1},
                {high, std::nextafter(end, 0x1p64), -1}
            };
            for (const auto& [i, d, order] : cases) {
                SCOPED_TRACE(i);
                SCOPED_TRACE(d);
                numeric_pair(Value{i}, Value{d}, order);
                numeric_pair(Value{d}, Value{i}, -order);
            }
            numeric_pair(Value{nullptr}, Value{odd_integer}, {});
            numeric_pair(Value{two53}, Value{nullptr}, {});
        }

        TEST_F(WeaveQLSql, W22_B_Chains)
        {
            seed();
            const Value a{odd_integer}, b{two53}, c{0x1.0000000000001p53};
            truth(ComparisonChain{{b, a, c}, {less, less}}, true);
            truth(ComparisonChain{{c, a, b}, {greater, greater}}, true);
            truth(ComparisonChain{{a, b, c}, {less_equal, less}}, false);
            truth(ComparisonChain{{b, op(first, op(list, a, c)), c}, {less, less}}, true);
            truth(ComparisonChain{{op(tuple, c), op(tuple, a), op(tuple, b)}, {greater, greater}}, true);
            truth(ComparisonChain{{b, a, Value{nullptr}}, {less, less}}, {});
            truth(op(less, Value{high - 1}, Value{high}), true);
            truth(op(less, b, c), true);
        }

        TEST_F(WeaveQLSql, W22_C_NumericPositions)
        {
            seed();
            const Value a{odd_integer}, b{two53}, missing{nullptr};
            const auto left = op(tuple, op(tuple, Value{"v"}, a), Value{"a"});
            const auto right = op(tuple, op(tuple, Value{"v"}, b), Value{"z"});
            truth(op(greater, left, right), true);
            truth(op(less, right, left), true);
            truth(op(equal, op(tuple, missing, a), op(tuple, missing, b)), false);
            truth(op(not_equal, op(tuple, a, missing), op(tuple, b, missing)), true);
            truth(op(greater, op(tuple, a, missing), op(tuple, b, missing)), true);
            truth(op(greater, op(tuple, missing, a), op(tuple, missing, b)), {});
            const auto absent = op(first, op(list, missing, op(tuple, a)));
            truth(op(equal, op(tuple, absent, a), op(tuple, op(tuple, b), b)), false);
            truth(op(in, op(tuple, a, absent), op(list, op(tuple, b, op(tuple, a)))), false);
            truth(op(in, op(tuple, b, absent), op(list, op(tuple, b, op(tuple, a)))), {});
            truth(op(equal, op(max, op(list, right, left)), left), true);
            truth(op(equal, op(min, op(list, left, right)), right), true);
        }

        TEST_F(WeaveQLSql, W22_D_ExplicitCandidates)
        {
            seed();
            const Value a{odd_integer}, b{two53}, neighbor{odd_integer - 1}, fraction{1.5};
            for (const auto& candidates : {op(list, a, fraction), op(list, fraction, a), op(list, a, fraction, a)}) {
                truth(op(in, a, candidates), true);
                truth(op(in, neighbor, candidates), false);
                truth(op(in, b, candidates), false);
                truth(op(not_in, b, candidates), true);
                truth(op(in, op(add, neighbor, Value{1}), candidates), true);
                truth(op(in, op(add, neighbor, Value{1.0}), candidates), false);
            }
            truth(op(not_in, a, op(list, b, fraction)), true);
            truth(op(in, b, op(list, a, Value{nullptr})), {});
            truth(op(not_in, a, op(list, Value{nullptr}, b)), {});
            truth(op(in, a, op(list, Value{nullptr}, a, b)), true);
            truth(op(in, a, op(list)), false);
            truth(op(not_in, b, op(list)), true);
        }

        TEST_F(WeaveQLSql, W22_D_EventAffinityAndSearch)
        {
            seed();
            daemon::Sql(file).exec("UPDATE events SET tid=9007199254740993 WHERE ingestion_id=1;"
                                   "UPDATE events SET tid=9007199254740992 WHERE ingestion_id=2;");
            const Value a{odd_integer}, b{two53};
            const auto source = subquery({.limit = 1});
            const auto ids = field_of(source, Field::tid);
            const auto keys = op(tuple, field_of(source, Field::pid), op(tuple, ids));
            truth(op(in, a, ids), true);
            truth(op(in, b, ids), false);
            truth(op(in, b, op(add, ids, Value{0})), false);
            truth(op(in, b, op(add, ids, Value{0.0})), true);
            truth(op(in, op(tuple, Value{1}, op(tuple, b)), keys), false);
            truth(op(in, op(tuple, Value{1}, op(tuple, a)), keys), true);
            truth(op(equal, op(max, ids), b), false);
            EXPECT_EQ(select(op(equal, Field::tid, b)), Ids{2});
            EXPECT_EQ(select(op(in, Field::tid, op(list, b, Value{1.5}))), Ids{2});
            EXPECT_EQ(select(op(in, Field::tid, op(list, a, Value{1.5}))), Ids{1});
            EXPECT_EQ(select(op(in, b, op(list, Field::tid, Value{1.5}))), Ids{2});
            EXPECT_EQ(select(op(in, b, op(list, Value{1.5}, Field::tid))), Ids{2});
            const Program input{.bindings = {{"x", op(first, op(list, a, b))}, {"y", b}, {"rows", source}},
                .query = {op(logical_and, since(), op(greater, Variable{"x"}, Variable{"y"}),
                    op(in, Variable{"x"}, field_of(Variable{"rows"}, Field::tid)))}};
            const auto search = SemanticAnalyzer::analyze_search(input,
                op(equal, op(tuple, Field::tid), op(tuple, Variable{"y"})));
            const QueryContext clock{Timestamp{50}};
            const auto query = generator.generate(search, clock, history(8, 1));
            EXPECT_EQ(query, generator.generate(search, clock, history(8, 1)));
            EXPECT_NE(std::find(query.parameters.begin(), query.parameters.end(), a), query.parameters.end());
            EXPECT_NE(std::find(query.parameters.begin(), query.parameters.end(), b), query.parameters.end());
            inspect("numeric_search", query, {2});
            EXPECT_EQ(run(generator.generate(search.program(), clock, history(8, 1))), Ids{1});
        }

        TEST_F(WeaveQLSql, W22_E_SelectionAndCalculation)
        {
            seed();
            const Value a{odd_integer}, b{two53}, fraction{1.5}, zero{0.0};
            const auto forward = op(list, a, b);
            const auto reverse = op(list, b, a);
            const auto chosen = op(first, forward);
            for (const auto& value : {chosen, op(last, reverse), op(single, op(list, chosen)),
                                      op(max, forward), op(max, reverse), op(min, op(list, a, Value{0x1p54}))}) {
                truth(op(equal, value, a), true);
                truth(op(greater, value, b), true);
            }
            truth(op(equal, op(min, forward), b), true);
            truth(op(equal, op(min, reverse), b), true);
            truth(op(is_null, op(single, forward)), true);
            truth(op(equal, op(add, chosen, Value{1}), b), true);
            truth(op(equal, op(subtract, chosen, Value{odd_integer - 1}), zero), true);
            truth(op(equal, op(multiply, chosen, Value{1}), b), true);
            truth(op(equal, op(negate, chosen), Value{-two53}), true);
            truth(op(equal, op(Opcode::abs, op(first, op(list, Value{low}, zero))), Value{0x1p63}), true);
            truth(op(equal, op(sum, op(list, a, Value{-two53})), zero), true);
            truth(op(equal, op(avg, op(list, a, Value{-two53})), zero), true);
            truth(op(equal, op(sum, op(list, Value{high}, Value{high}, zero)), Value{0x1p64}), true);
            truth(op(equal, op(sum, op(list, Value{1}, fraction, Value{nullptr})), Value{2.5}), true);
            truth(op(equal, op(avg, op(list, Value{1}, fraction)), Value{1.25}), true);
            truth(op(equal, op(sum, op(list, a, Value{0})), a), true);
            truth(op(equal, op(divide, chosen, Value{2}), Value{0x1p52}), true);
            truth(op(is_null, op(add, Value{high}, Value{1})), true);
        }

        TEST_F(WeaveQLSql, H_RepresentativeQueryPlans)
        {
            seed();
            inspect("forward", compile(since(), history(8, 2, 3)), {4,5});
            inspect("backward", compile(since(), history(8, 2, 6, desc)), {5,4});
            inspect("increment", compile(since(), {IncrementalPage{3, 7, 5}, 2}), {6,7});
            inspect("temporal", compile(op(equal, Field::time, time_at(20))), {4,5});
            const auto range = ComparisonChain{{time_at(20), Field::time, time_at(50)}, {less_equal, less}};
            inspect("temporal_range", compile(range), {1,3,4,5});
            inspect("combined", compile(range, history(8, 3, 1)), {3,4,5});
            auto search = SemanticAnalyzer::analyze_search({.query = {since()}},
                                                           op(greater_equal, Field::severity, NamedConstant{"error"}));
            inspect("navigation", sqlite.generate(search, QueryContext{Timestamp{}}, history(8, 1, 2)), {5});
            const auto q = subquery({.predicate = op(greater_equal, Field::severity, NamedConstant{"error"})});
            inspect("membership", compile(op(logical_and, since(), op(in, Field::pid, field_of(q, Field::pid)))),
                    {1,2,3,4,5,6,7,8}, false);
            inspect("aggregate", compile(op(logical_and, since(), op(equal, Field::time, op(min, field_of(q, Field::time))))),
                    {4,5}, false);
        }

        TEST_F(WeaveQLSql, W31_B_IntermediatePlans)
        {
            seed();
            daemon::Sql(file).exec("DELETE FROM events WHERE ingestion_id>5;"
                                   "UPDATE database_state SET last_ingestion_id=5;"
                                   "UPDATE events SET blob=zeroblob(4194304)");
            const auto events = subquery({});
            const auto begin = op(first, events);
            const auto end = op(last, events);
            const auto pid = [](Expression event) { return field_of(std::move(event), Field::pid); };
            const auto fields = [&](const Expression& event, const char* host, int tid) {
                return op(equal, op(tuple, pid(event), field_of(event, Field::hostname), field_of(event, Field::tid)),
                          op(tuple, Value{1}, Value{std::string(host)}, Value{tid}));
            };
            const auto measure = [&](const std::string& label, const GeneratedQuery& query) {
                inspect(label, query, {1});
                auto stmt = prepare(query);
                ASSERT_EQ(sqlite3_step(stmt.get()), SQLITE_ROW);
                ASSERT_EQ(sqlite3_step(stmt.get()), SQLITE_DONE);
                RecordProperty(label + "_sort", sqlite3_stmt_status(stmt.get(), SQLITE_STMTSTATUS_SORT, 0));
                RecordProperty(label + "_steps", sqlite3_stmt_status(stmt.get(), SQLITE_STMTSTATUS_VM_STEP, 0));
                if (label != "content") {
                    const int old = sqlite3_limit(db.get(), SQLITE_LIMIT_LENGTH, 65536);
                    EXPECT_EQ(run(query), Ids{1});
                    sqlite3_limit(db.get(), SQLITE_LIMIT_LENGTH, old);
                }
            };
            const auto sample = [&](const std::string& label, Expression filter) {
                measure(label, compile(op(logical_and, since(), std::move(filter)), history(5, 1)));
            };
            sample("ordinary", Value{true});
            sample("event_pid", op(equal, pid(begin), Value{1}));
            sample("field_pid", op(equal, op(first, field_of(events, Field::pid)), Value{1}));
            sample("multi_first", fields(begin, "a", 11));
            sample("multi_last", fields(end, "a", 15));
            sample("ordered", op(equal, pid(op(first, subquery({.order_by = {{Field::time}}}))), Value{1}));
            sample("limited", op(equal, pid(op(first, subquery({.limit = 3}))), Value{1}));
            sample("both", op(equal, pid(begin), pid(end)));
            sample("size_only", op(equal, op(length, field_of(begin, Field::blob)), Value{4194304}));
            sample("content", op(equal, field_of(begin, Field::blob), Field::blob));
        }

        TEST_F(WeaveQLSql, W31_E_OneEndpointPerDirection)
        {
            seed();
            const auto compile_aliases = [&] {
                const auto events = subquery({.order_by = {{Field::time}, {Field::pid}}, .limit = 3});
                const auto keys = op(tuple, field_of(Variable{"a"}, Field::counter),
                                     field_of(Variable{"b"}, Field::hostname), field_of(Variable{"b"}, Field::counter),
                                     field_of(Variable{"c"}, Field::counter));
                const auto expected = op(tuple, Value{102}, Value{"b"}, Value{102}, Value{104});
                const auto input = SemanticAnalyzer::analyze({
                    .bindings = {{"a", op(first, events)}, {"b", Variable{"a"}}, {"c", op(last, events)}},
                    .query = {op(logical_and, since(), op(equal, keys, expected))}});
                return generator.generate(input, QueryContext{Timestamp{17}}, history(8, 1));
            };
            const auto query = compile_aliases();
            EXPECT_EQ(query, compile_aliases());
            EXPECT_EQ(run(query), Ids{1});
            const auto nested = query.sql.substr(0, query.sql.find("SELECT m.ingestion_id"));
            EXPECT_EQ(nested.find("blob"), nested.npos);
            EXPECT_EQ(nested.find("message"), nested.npos);
            EXPECT_EQ(nested.find("SELECT *"), nested.npos);
            const auto first_end = nested.find("AS MATERIALIZED");
            ASSERT_NE(first_end, nested.npos);
            const auto last_end = nested.find("AS MATERIALIZED", first_end + 1);
            ASSERT_NE(last_end, nested.npos);
            EXPECT_EQ(nested.find("AS MATERIALIZED", last_end + 1), nested.npos);
            EXPECT_EQ(nested.find("hostname", last_end), nested.npos);
        }

        TEST_F(WeaveQLSql, W32_G_ThreeValuedCalendarComparisons)
        {
            seed();
            const Value d{Date{1970,1,1}}, tod{TimeOfDay{40}}, missing{nullptr};
            const auto ts = time_at(40);
            const auto left = op(tuple, ts, op(tuple, ts, Value{9'007'199'254'740'993LL}));
            const auto right = [&](const Value& t, const Value& number) {
                return op(tuple, d, op(tuple, t, number));
            };
            const Value rounded{0x1p53}, exact{9'007'199'254'740'993LL};
            truth(op(equal, left, right(tod, exact)), true);
            truth(op(equal, left, right(tod, rounded)), false);
            truth(op(in, left, op(list, right(tod, exact))), true);
            truth(op(in, left, op(list, right(tod, rounded))), false);
            truth(op(in, left, op(list, right(missing, exact))), {});
            truth(op(equal, left, right(missing, rounded)), false);
            truth(op(in, time_at(41), op(list, tod, missing)), {});
            truth(op(not_in, ts, op(list, d, missing)), false);
            truth(op(not_in, time_at(-1), op(list, d, missing)), {});
            truth(op(equal, op(extract_tod, op(first, op(list, missing, ts))), tod), {});
            truth(op(equal, op(extract_date, op(last, op(list, ts, missing))), d), {});
        }

        TEST_F(WeaveQLSql, W33_I_CalendarPlans)
        {
            seed();
            // UTC, 2026-11-30 22:00 through 2026-12-01 22:00 exclusive.
            constexpr std::int64_t start = 1'796'076'000'000'000'000;
            constexpr std::int64_t end = 1'796'162'400'000'000'000;
            daemon::Sql(file).exec(R"(
                UPDATE events SET utc_ns = CASE ingestion_id
                    WHEN 1 THEN 1796075999999999999 WHEN 2 THEN 1796076000000000000
                    WHEN 3 THEN 1796135400000000000 WHEN 4 THEN 1796162399999999999
                    WHEN 5 THEN 1796162400000000000 ELSE 1796166000000000000 END;
            )");
            const Date day{2026,12,1};
            const auto equals = op(equal, Field::time, Value{day});
            const QueryContext clock{Timestamp{start}, 120};
            const auto input = SemanticAnalyzer::analyze({.query = {equals}});
            const auto q = generator.generate(input, clock, history());
            EXPECT_EQ(q, generator.generate(input, clock, history()));
            EXPECT_EQ(q.sql.find("lw_date"), q.sql.npos);
            EXPECT_NE(q.sql.find("utc_ns >= ?"), q.sql.npos);
            EXPECT_NE(q.sql.find("utc_ns < ?"), q.sql.npos);
            EXPECT_EQ(std::count(q.parameters.begin(), q.parameters.end(), time_at(start)), 1);
            EXPECT_EQ(std::count(q.parameters.begin(), q.parameters.end(), time_at(end)), 1);
            inspect("day", q, {2,3,4}, false);
            inspect("utc", generator.generate(input, QueryContext{Timestamp{}}, history()), {3,4,5,6,7,8}, false);
            const auto generate = [&](Expression predicate) {
                return generator.generate(SemanticAnalyzer::analyze({.query = {std::move(predicate)}}), clock, history());
            };
            const auto absolute = generate(ComparisonChain{{time_at(start), Field::time, time_at(end)},
                                                            {less_equal, less}});
            EXPECT_EQ(run(absolute), run(q));
            const auto range = generate(ComparisonChain{{Value{day}, Field::time, Value{Date{2026,12,2}}},
                                                         {less_equal, less}});
            EXPECT_EQ(range.sql.find("lw_date"), range.sql.npos);
            inspect("range", range, {2,3,4}, false);
            const auto recurring = generate(op(logical_and, equals,
                op(less, Field::time, Value{TimeOfDay::hms(0,30)})));
            EXPECT_NE(recurring.sql.find("lw_tod("), recurring.sql.npos);
            EXPECT_EQ(std::count(recurring.parameters.begin(), recurring.parameters.end(), Value{120}), 1);
            EXPECT_EQ(std::count(recurring.parameters.begin(), recurring.parameters.end(),
                                 Value{TimeOfDay::hms(0,30)}), 1);
            inspect("recurring", recurring, {2}, false);
            const auto local = generate(op(equal, Field::time, Value{LocalDateTime{day, {}}}));
            EXPECT_NE(std::find(local.parameters.begin(), local.parameters.end(), time_at(start)), local.parameters.end());
            EXPECT_EQ(local.sql.find("17960760"), local.sql.npos);
            inspect("local", local, {2}, false);
            const auto events = subquery({.order_by = {{Field::time}}, .limit = 2});
            const auto stamp = field_of(op(first, events), Field::time);
            const auto nested = generate(op(logical_and, op(equal, op(extract_date, Field::time),
                op(extract_date, Variable{"NOW"})), op(equal, op(extract_tod, stamp), Value{TimeOfDay{}})));
            inspect("nested", nested, {2,3,4}, false);
            const auto prefix = nested.sql.substr(0, nested.sql.find("SELECT m.ingestion_id"));
            EXPECT_NE(prefix.find("utc_ns"), prefix.npos);
            EXPECT_EQ(prefix.find("message"), prefix.npos);
            EXPECT_EQ(prefix.find("blob"), prefix.npos);
            EXPECT_EQ(nested.sql.find("lw_date"), nested.sql.npos);
        }

        TEST_F(WeaveQLSql, W41_H_GroupedSelections)
        {
            seed();
            daemon::Sql(file).exec("UPDATE events SET utc_offset_minutes=600 WHERE pid=2");
            const Ids all{1,2,3,4,5,6,7,8};
            for (const auto& [filter,expected] : std::vector<std::pair<std::string,Ids>>{
                {"TRUE = (NOT FALSE)",all},
                {"(local_time IS NULL) = TRUE",{1,2,5,6,8}},
                {"TRUE = (NOT (FALSE = FALSE))",{}},
                {"NOT local_time IS NULL",{3,4,7}},
                {"@18:00 > local_time >= @09:00",{3,4,7}},
                {"NOT pid IN (1, 2)",{6}},
                {"pid = 1 OR pid = 2 AND hostname = 'b'",{1,2,4,5,8}},
                {"(hostname,pid) IN (('A',1),('B',2)) NOCASE",{1,4,5}},
                {"hostname NOT LIKE 'A' NOCASE AND pid = 1",{2,8}},
                {"1 << pid + 1 = 8",{3,4,7}},
                {"pid = FIRST({ORDER BY time DESC LIMIT 1}).pid",{3,4,7}}}) {
                SCOPED_TRACE(filter);
                const auto plan = SemanticAnalyzer::analyze(parse_program("time >= $NOW - 1h AND (" + filter + ")"));
                EXPECT_EQ(run(generator.generate(plan, QueryContext{Timestamp{50}}, history())),expected);
            }
        }

        TEST_F(WeaveQLSql, W4_D_PrecedenceAndBitOperations)
        {
            seed();
            // Truth and its negation must examine the same event.
            daemon::Sql(file).exec("DELETE FROM events WHERE ingestion_id > 1");
            for (auto text : {"NOT false AND true OR false", "true OR false AND false",
                "+2 + 3 * 4 = 14", "-(3+4) = -7", "17 % 5 = 2", "3 / 2 = 1.5",
                "1 << 2 + 1 = 8", "(-1 << 63) = -9223372036854775808", "-4 >> 1 = -2",
                "0b101 ^ 3 = 6", "~0 = -1", "1 | 2 & 2 = 2", "(record_crc & 0xFF) = 201",
                "('ab' || 'cd') <> 'ad'", "1 != 2", "1 < pid+1 <= 2", "3 > pid >= 1",
                "9007199254740993 > 9007199254740992.0", "0x7FFF_FFFF_FFFF_FFFF > 0",
                "NOT (1 = 2)", "NULL IS NULL", "1 IS NOT NULL"})
                truth(parse_expression(text),true);
            for (auto text : {"(1 << -1) = 0","(1 >> 64) = 0","(1 ^ NULL) = 0","~NULL = 0",
                              "(9223372036854775807 + 1) = 0"})
                truth(parse_expression(text),{});
        }

        TEST_F(WeaveQLSql, W4_F_TuplesAndCandidateLists)
        {
            seed();
            // Truth and its negation must examine the same event.
            daemon::Sql(file).exec("DELETE FROM events WHERE ingestion_id > 1");
            for (auto text : {"() = ()", "(pid,) IN ((1,), (2,))", "pid IN (1)", "pid IN [1, 2]",
                "(hostname,pid) IN (('a',1),('b',2))", "(pid,(tid,hostname)) IN [(1,(11,'a'))]",
                "(hostname,pid) IN {pid=1}.(hostname,pid)", "pid IN {hostname='a'}.pid",
                "pid NOT IN []"})
                truth(parse_expression(text), true);
            truth(parse_expression("pid IN (2,NULL)"), {});
            truth(parse_expression("(pid,tid) IN [(1,NULL)]"), {});
            truth(parse_expression("(pid,tid) IN [(2,NULL)]"), false);
        }

        TEST_F(WeaveQLSql, W4_G_SubqueryAndReductions)
        {
            seed();
            for (auto text : {"COUNT({}) = 8", "EXISTS({LIMIT 1})", "COUNT({ORDER BY pid LIMIT 3}) = 3",
                "FIRST({ORDER BY hostname ASC, time DESC}).counter = 107",
                "LAST({LIMIT 3}).message = ''", "SINGLE({pid=3}).counter=106",
                "COUNT({pid IN {pid=1}.pid}) = 4", "MIN({}.time) = @1970-01-01T00:00:00.000000010Z",
                "MAX({}.pid)=3", "SUM([1,2,3])=6", "AVG([1,2])=1.5", "LENGTH([1,2])=2",
                "FIRST({}).time.date = @1970-01-01", "FIRST({}.time.tod) = @00:00:00.000000040"})
                truth(parse_expression(text), true);
            EXPECT_THROW((void)SemanticAnalyzer::analyze(parse_program(
                "time >= $NOW AND (hostname,pid) IN ({}.hostname,{}.pid)")), SemanticError);
        }

        TEST_F(WeaveQLSql, W4_H_LocalNoCase)
        {
            seed();
            for (auto s : {"'Server' = 'SERVER' NOCASE", "'Server' != 'SERVER'",
                "'a' < 'B' < 'c' NOCASE", "'TIMEout' LIKE '%time_ut' NOCASE",
                "'TIMEout' NOT LIKE '%time_ut'", "'Connection' CONTAINS 'nNE' NOCASE",
                "'Error:disk' STARTS WITH 'ERROR' NOCASE", "'x.CPP' ENDS WITH '.cpp' NOCASE",
                "'a' NOT CONTAINS 'B' NOCASE", "'a' NOT STARTS WITH 'z' NOCASE",
                "'a' NOT ENDS WITH 'b' NOCASE", "'a' IN ('B','A') nocase",
                "'a' NOT IN ['B','C'] NOCASE", "'A' = 'a' NOCASE AND 'A' <> 'a'",
                "('A',(1, 'B')) IN [('a',(1,'b'))] NOCASE", "('A',1) IN {}.(hostname,pid) NOCASE",
                "('A',9007199254740993) <> ('a',9007199254740992.0) NOCASE",
                "E'A\\u0000B' = E'a\\u0000b' NOCASE", "E'A\\u0000B' <> E'a\\u0000c' NOCASE",
                "E'\\u00C9' <> E'\\u00E9' NOCASE", "E'\\u03B2' LIKE '_'",
                "SUBSTRING(E'a\\u03B2c',2,1) = E'\\u03B2'"}) {
                SCOPED_TRACE(s);
                truth(parse_expression(s),true);
            }
            for (auto s : {"'abc' NOT LIKE 'A%' NOCASE","'a' NOT CONTAINS 'A' NOCASE",
                           "'a' NOT STARTS WITH 'A' NOCASE","'a' NOT ENDS WITH 'A' NOCASE"})
                truth(parse_expression(s), false);
            for (auto s : {"NULL = 'a' NOCASE","NULL NOT LIKE 's' NOCASE",
                           "'abc' IN ('ABCX', NULL) NOCASE", "('a',1) IN (('A',NULL)) NOCASE"})
                truth(parse_expression(s),{});
            for (auto s : {"pid=3 NOCASE","severity IN [@INFO] NOCASE","1 < 2 < 3 NOCASE"})
                EXPECT_THROW((void)SemanticAnalyzer::analyze(parse_program(std::string("time >= $NOW AND ") + s)),
                             SemanticError);
        }

        TEST_F(WeaveQLSql, W4_K_ElapsedAndSourceSql)
        {
            seed();
            const auto plan = SemanticAnalyzer::analyze(parse_program(
                "time >= $NOW - 1h AND severity >= @error"));
            const auto query = generator.generate(plan, QueryContext{Timestamp{50}}, history());
            EXPECT_EQ(run(query), (Ids{5,6,7,8}));
            EXPECT_EQ(query, compile(op(logical_and, op(greater_equal, Field::time,
                op(subtract, Variable{"NOW"}, span_of(3600000000000LL))), op(greater_equal, Field::severity,
                Value{Severity::error}))));
            RecordProperty("elapsed",query.sql);
            const auto local = generator.generate(SemanticAnalyzer::analyze(parse_program(
                "time >= $NOW - 1d AND @09:00 <= local_time < @18:00")), QueryContext{Timestamp{50}, 60}, history());
            EXPECT_TRUE(run(local).empty());
            EXPECT_NE(local.sql.find("lw_tod("), local.sql.npos);
            EXPECT_NE(local.sql.find("m.utc_offset_minutes"), local.sql.npos);
            RecordProperty("source",local.sql);
            const auto nested = generator.generate(SemanticAnalyzer::analyze(parse_program(
                "time >= $NOW - 1d AND FIRST({}).local_time.date = @2026-12-01")), QueryContext{Timestamp{50}}, history());
            EXPECT_TRUE(run(nested).empty());
            const auto ctes = nested.sql.substr(0, nested.sql.find("SELECT m.ingestion_id"));
            EXPECT_NE(ctes.find("utc_offset_minutes"), ctes.npos);
            EXPECT_EQ(ctes.find("blob"), ctes.npos);
            RecordProperty("nested",nested.sql);
        }

    } // namespace

} // namespace logweaver::impl::query
