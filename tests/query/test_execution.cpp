// File: tests/query/test_execution.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/query/text.hpp"
#include "../../src/query/sqliteexecutor.hpp"
#include "../../src/query/sqlitelayout.hpp"
#include "../../src/daemon/sqlitedatabase.hpp"
#include "../../src/platform/clock.hpp"
#include "../daemon/sql.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <limits>
#include <string_view>


namespace logweaver::impl::query {

    struct SQLiteReaderTestAccess {
        static sqlite3* connection(SQLiteQueryExecutor& reader) { return reader.db_.get(); }
    };

    namespace {

        namespace fs = std::filesystem;
        using enum Opcode;
        using enum PageStatus;
        using Error = ExecutionErrorCode;
        using Ids = std::vector<std::int64_t>;
        constexpr auto high = std::numeric_limits<std::int64_t>::max();
        constexpr auto huge = std::numeric_limits<std::uint64_t>::max();
        constexpr auto hour = 3'600'000'000'000LL;
        constexpr auto desc = Direction::descending;

        auto since()
        {
            return op(greater_equal, Field::time, Value{Timestamp{0}});
        }

        auto program(Expression filter = Value{true})
        {
            return SemanticAnalyzer::analyze({.query = {op(logical_and, since(), std::move(filter))}});
        }

        void expect_error(Error code, auto action)
        {
            try {
                action();
                FAIL() << "Expected an execution diagnostic";
            } catch (const ExecutionError& error) {
                EXPECT_EQ(error.code, code) << error.what();
            }
        }

        void idle(SQLiteQueryExecutor& reader)
        {
            auto* db = SQLiteReaderTestAccess::connection(reader);
            EXPECT_EQ(sqlite3_db_readonly(db, "main"), 1);
            EXPECT_TRUE(sqlite3_get_autocommit(db));
            EXPECT_EQ(sqlite3_txn_state(db, "main"), SQLITE_TXN_NONE);
            EXPECT_EQ(sqlite3_next_stmt(db, nullptr), nullptr);
        }

        Ids ids(const QueryChunk& chunk)
        {
            Ids result;
            for (auto entry : chunk.entries)
                result.push_back(entry.ingestion_id);
            return result;
        }

        class WeaveQLExecution : public ::testing::Test {
        protected:
            const fs::path directory = fs::temp_directory_path() /
                ("LogWeaverReader" + std::to_string(platform::new_uuid().low));
            const fs::path file = directory / "logweaver.db";
            Timestamp time{12 * hour};
            int samples{};
            const AnalyzedProgram all = program();
            bool created{};

            void SetUp() override
            {
                created = fs::create_directory(directory);
                ASSERT_TRUE(created);
                daemon::SQLiteDatabase{directory};
            }

            void TearDown() override
            {
                if (created)
                    fs::remove_all(directory);
            }

            SQLiteQueryExecutor reader(ChunkLimits limits = {})
            {
                return SQLiteQueryExecutor(file, limits, [&] { ++samples; return time; });
            }

            void write(const std::string& sql)
            {
                daemon::Sql(file).exec(sql.c_str());
            }

            void append(std::int64_t id, std::int64_t occurrence = 1, int severity = 2)
            {
                const auto key = std::to_string(id);
                write("BEGIN IMMEDIATE; INSERT INTO events VALUES (X'01020304050607081112131415161718'," +
                      key + ",4294967295,3,47,38,2," + std::to_string(occurrence) +
                      ",'host','app',23,42," + std::to_string(severity) + ",'tag','msg','raw',X'0001FF',NULL," +
                      key + "); UPDATE database_state SET last_ingestion_id=" + key + "; COMMIT;");
            }

            QueryChunk pull(SQLiteQueryExecutor& db, const auto& input, const QueryRequest& request)
            {
                QueryExecutor& executor = db;
                auto result = executor.execute(input, request);
                idle(db);
                EXPECT_EQ(result.status == exhausted, !result.next);
                if (result.next)
                    EXPECT_FALSE(result.entries.empty());
                if (result.entries.empty()) {
                    EXPECT_FALSE(result.first_id());
                    EXPECT_FALSE(result.last_id());
                } else {
                    EXPECT_EQ(result.first_id(), result.entries.front().ingestion_id);
                    EXPECT_EQ(result.last_id(), result.entries.back().ingestion_id);
                }
                return result;
            }
        };

        TEST_F(WeaveQLExecution, OriginalTimeNeverPositionsAPage)
        {
            using Entries = std::vector<EventIndexEntry>;
            const Entries rows{{101, {1100}}, {102, {1300}}, {103, {1500}}, {104, {1200}}, {105, {1600}}};
            for (auto entry : rows)
                append(entry.ingestion_id, entry.time.ns);
            auto db = reader();
            const auto first = pull(db, all, InitialRequest{3});
            ASSERT_EQ(first.entries, Entries(rows.begin(), rows.begin() + 3));
            ASSERT_EQ(first.status, more_pages);
            ASSERT_TRUE(first.next);
            EXPECT_EQ(std::get<HistoricalPage>(first.next->page).position, 103);
            const auto second = pull(db, all, *first.next);
            EXPECT_EQ(second.entries, Entries(rows.begin() + 3, rows.end()));
            EXPECT_EQ(second.last_id(), 105);
            EXPECT_EQ(second.status, exhausted);
            const auto reverse = pull(db, all, InitialRequest{5, desc});
            EXPECT_EQ(reverse.entries, Entries(rows.rbegin(), rows.rend()));
            append(106, 0);
            append(107, high);
            append(108, 0);
            const auto late = pull(db, all, IncrementRequest{first.start.origin, 3, 105});
            EXPECT_EQ(late.entries, (Entries{{106, {0}}, {107, {high}}, {108, {0}}}));
            EXPECT_EQ(late.completed_through(), 108);
            for (auto* page : {&first, &second, &reverse, &late}) {
                const auto payload = db.get_events(ids(*page));
                ASSERT_EQ(page->entries.size(), payload.results.size());
                for (size_t i = 0; i < page->entries.size(); ++i) {
                    const auto& event = payload.results[i].event;
                    ASSERT_TRUE(event);
                    EXPECT_EQ(page->entries[i], (EventIndexEntry{event->ingestion_id, event->time}));
                }
            }
        }

        TEST_F(WeaveQLExecution, W43_E_OriginsCannotCrossDatabaseInstances)
        {
            append(1);
            append(2);
            auto db = reader();
            QueryExecutor& executor = db;
            const auto state = executor.database_state();
            EXPECT_EQ(state, daemon::SQLiteDatabase{directory}.database_state());
            idle(db);
            const auto first = pull(db, all, InitialRequest{1});
            ASSERT_TRUE(first.next);
            const auto origin = first.start.origin;
            EXPECT_EQ(origin.database_id, state.database_id);
            EXPECT_EQ(origin.history, state.last_ingestion_id);
            EXPECT_EQ(first.next->origin.database_id, origin.database_id);

            const auto folder = directory / "independent";
            daemon::SQLiteDatabase{folder};
            const auto path = folder / "logweaver.db";
            daemon::Sql(path).exec("UPDATE database_state SET last_ingestion_id=2");
            SQLiteQueryExecutor other(path);
            ASSERT_NE(other.database_state().database_id, origin.database_id);
            const auto nav = analyze_navigation("time >= @1970-01-01T00:00Z", "severity >= @info");
            for (const QueryRequest& request : std::array<QueryRequest, 4>{
                     first.start, *first.next, HistoryRequest{origin, 1, 1}, IncrementRequest{origin, 1, 2}}) {
                expect_error(Error::database_mismatch, [&] { (void)other.execute(all, request); });
                expect_error(Error::database_mismatch, [&] { (void)other.execute(nav, request); });
                idle(other);
            }

            append(5);
            auto reopened = reader();
            EXPECT_EQ(ids(pull(reopened, all, *first.next)), Ids{2});
            const auto next = pull(reopened, all, IncrementRequest{origin, 1, 2});
            EXPECT_EQ(ids(next), Ids{5});
            EXPECT_EQ(next.start.origin.database_id, state.database_id);
            EXPECT_EQ(next.start.origin.history, 2);
            EXPECT_EQ(reopened.database_state(), (DatabaseState{state.database_id, 5}));
            EXPECT_EQ(ids(pull(reopened, nav, HistoryRequest{origin, 1, 1})), Ids{2});
        }

        TEST_F(WeaveQLExecution, W43_E_ReplacementAndMalformedState)
        {
            append(1);
            const auto start = [&] {
                auto db = reader();
                return pull(db, all, InitialRequest{1}).start;
            }();
            fs::rename(file, directory / "old.db");
            daemon::SQLiteDatabase{directory};
            append(1);
            {
                auto db = reader();
                expect_error(Error::database_mismatch, [&] { (void)db.execute(all, start); });
                idle(db);
            }
            write("UPDATE database_state SET database_id=zeroblob(16)");
            expect_error(Error::incompatible_schema, [&] { (void)reader(); });
        }

        TEST_F(WeaveQLExecution, W43_D_BackwardSeekKeepsNestedHorizon)
        {
            append(2, 10 * hour, 2);
            append(5, 9 * hour, 3);
            append(7, 11 * hour, 4);
            append(9, 9 * hour - 1, 2);
            write("UPDATE events SET utc_offset_minutes=60");
            auto db = reader();
            const auto input = analyze_text(
                "LET $errors = { severity >= @error }; "
                "@1970-01-01T09:00Z <= time AND time < @1970-01-01T12:00Z "
                "AND @10:00 <= local_time < @12:00 AND pid IN $errors.pid");
            // The only nested match is above P, outside the outer local-time filter.
            const auto a = pull(db, input, InitialRequest{1, desc});
            EXPECT_EQ(ids(a), Ids{5});
            ASSERT_TRUE(a.next);
            EXPECT_EQ(ids(pull(db, input, *a.next)), Ids{2});
            EXPECT_TRUE(ids(pull(db, input, HistoryRequest{a.start.origin, 3, 0, desc})).empty());
            EXPECT_EQ(ids(pull(db, input, InitialRequest{3})), (Ids{2, 5}));
        }

        TEST_F(WeaveQLExecution, W43_H_CoverageAndSourceIdentity)
        {
            write("WITH RECURSIVE seq(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM seq WHERE i<2048) "
                  "INSERT INTO events SELECT zeroblob(16),i,0,0,0,0,0,i,'h','a',1,2,i%8,'t','m','',"
                  "X'',NULL,i FROM seq; UPDATE database_state SET last_ingestion_id=2048");
            daemon::Sql sql(file);
            const auto plan = sql.plan("SELECT ingestion_id FROM events WHERE ingestion_id>? AND ingestion_id<=? "
                                       "AND utc_ns>=? AND severity>=? ORDER BY ingestion_id LIMIT ?");
            EXPECT_NE(plan.find("SEARCH"), plan.npos) << plan;
            EXPECT_NE(plan.find("COVERING INDEX events_cover"), plan.npos) << plan;
            EXPECT_EQ(plan.find("TEMP B-TREE"), plan.npos) << plan;
            for (auto direction : {"ASC", "DESC"}) {
                const auto suffix = std::string(" FROM events AS m WHERE m.ingestion_id>? AND m.ingestion_id<=? "
                                                "AND m.utc_ns>=? AND m.severity>=? ORDER BY m.ingestion_id ") +
                                    direction + " LIMIT ?";
                const auto before = sql.plan(("SELECT m.ingestion_id" + suffix).c_str());
                const auto after = sql.plan(("SELECT m.ingestion_id, m.utc_ns" + suffix).c_str());
                EXPECT_EQ(after, before);
                EXPECT_NE(after.find("COVERING INDEX events_cover"), after.npos) << after;
                EXPECT_EQ(after.find("TEMP B-TREE"), after.npos);
            }
            const auto lookup = sql.plan("SELECT record_crc FROM events WHERE storage_id=? AND counter=?");
            EXPECT_NE(lookup.find("events_identity"), lookup.npos) << lookup;
        }

        TEST_F(WeaveQLExecution, W42_A_C_SparsePages)
        {
            for (const auto id : {100,105,108,109,120,180})
                append(id, 200 - id, id == 108 ? 1 : 4);
            auto db = reader({2,1});
            const auto filter = analyze_text("time >= @1970-01-01 AND severity >= @error");
            const auto origin = pull(db,filter,InitialRequest{3}).start.origin;
            const auto a = pull(db,filter,HistoryRequest{origin,3,100});
            EXPECT_EQ(ids(a),(Ids{105,109}));
            EXPECT_EQ(a.status,more_in_page);
            append(181,1,4);
            const auto b = pull(db,filter,a.next.value());
            EXPECT_EQ(ids(b),Ids{120});
            EXPECT_EQ(b.status,more_pages);
            EXPECT_EQ(ids(pull(db,filter,a.next.value())),Ids{120});
            EXPECT_EQ(ids(pull(db,filter,b.next.value())),Ids{180});
            EXPECT_EQ(ids(pull(db,filter,HistoryRequest{origin,2,180,desc})),(Ids{120,109}));
            EXPECT_TRUE(ids(pull(db,filter,HistoryRequest{origin,2,180})).empty());
        }

        TEST_F(WeaveQLExecution, W42_B_K_NavigationAndData)
        {
            append(1,10);
            append(4,20,4);
            append(8,30,4);
            write("UPDATE events SET utc_offset_minutes=600 WHERE ingestion_id=4");
            const auto search = analyze_navigation(
                "time >= $NOW - 1d AND severity >= $level AND (hostname,pid) IN (('HOST',23)) NOCASE",
                "local_time IS NOT NULL AND @09:00 <= local_time < @18:00 AND "
                "message LIKE 'M%' NOCASE AND SUBSTRING(message,2,2) = 'sg' AND blob = X'0001FF'",
                {{"level",{ScalarType::severity}}});
            auto db = reader();
            const auto origin = pull(db,search.program(),InitialRequest{10,Direction::ascending,-60,
                bind_parameters(search.program(),{{"level",Value{Severity::error}}})}).start.origin;
            const auto hit = pull(db,search,HistoryRequest{origin,1,1});
            ASSERT_EQ(ids(hit),Ids{4});
            EXPECT_EQ(hit.start.origin.parameters,origin.parameters);
            const auto batch = db.get_events(ids(hit));
            ASSERT_TRUE(batch.results.at(0).event);
            EXPECT_EQ(batch.results[0].event->message,"msg");
            EXPECT_EQ(batch.results[0].event->utc_offset_minutes,600);
            idle(db);
        }

        TEST_F(WeaveQLExecution, W42_D_FilteredUpperBoundary)
        {
            auto db = reader({1});
            append(1,100);
            const auto filter = program(op(equal,Field::severity,NamedConstant{"error"}));
            const auto origin = pull(db,filter,InitialRequest{10}).start.origin;
            append(10,10,4);
            append(20,5,4);
            append(30,1);
            const auto a = pull(db,filter,IncrementRequest{origin,1,1});
            EXPECT_EQ(ids(a),Ids{10});
            append(40,2,4);
            const auto b = pull(db,filter,a.next.value());
            EXPECT_EQ(ids(b),Ids{20});
            EXPECT_EQ(b.completed_through(),30);
            EXPECT_EQ(ids(pull(db,filter,IncrementRequest{origin,1,30})),Ids{40});
        }

        TEST_F(WeaveQLExecution, W42_E_OrderedPositions)
        {
            for (const auto id : {1,2,3,5,7,9})
                append(id);
            auto db = reader();
            for (const auto& input : std::vector<Ids>{{},{1},{1,2,3},{3,2,1},{7,1,9,2},{5,5,5},
                                                     {3,100,3,1},{100,1,101},{100,101,high}}) {
                const auto batch = db.get_events(input);
                ASSERT_EQ(batch.results.size(),input.size());
                for (std::size_t i = 0; i < input.size(); ++i) {
                    const auto& row = batch.results[i];
                    EXPECT_EQ(row.ingestion_id,input[i]);
                    ASSERT_EQ(bool(row.event),input[i] < 100);
                    if (row.event) {
                        EXPECT_EQ(row.event->ingestion_id,input[i]);
                        EXPECT_EQ(row.event->counter,input[i]);
                    }
                }
                idle(db);
            }
            append(high);
            EXPECT_EQ(db.get_events(Ids{high}).results.at(0).event->counter,high);
        }

        TEST_F(WeaveQLExecution, W42_F_AtomicLimits)
        {
            append(1);
            append(2);
            const auto bytes = sizeof(RetrievedEvent) + 16;
            auto db = reader({1,bytes,1024,3});
            const auto shared = db.get_events(Ids{1,99,1});
            ASSERT_EQ(shared.results.size(),3u);
            EXPECT_EQ(shared.results[0].event,shared.results[2].event);
            EXPECT_EQ(shared.bytes,bytes);
            expect_error(Error::request_limit,[&] { (void)db.get_events(Ids{1,99,1,99}); });
            idle(db);
            // The second distinct event arrives in another statement.
            auto* raw = SQLiteReaderTestAccess::connection(db);
            sqlite3_limit(raw,SQLITE_LIMIT_VARIABLE_NUMBER,1);
            expect_error(Error::request_limit,[&] { (void)db.get_events(Ids{1,99,2}); });
            idle(db);
            write("UPDATE events SET message=printf('%04096d',1) WHERE ingestion_id=2");
            for (const auto& list : std::vector<Ids>{{2,1},{99,2},{2,2}})
                expect_error(Error::request_limit,[&] { (void)db.get_events(list); });
            const auto one = db.get_events(Ids{2});
            EXPECT_GT(one.bytes,bytes);
            EXPECT_EQ(one.results.at(0).event->message.size(),4096u);
            idle(db);
        }

        TEST_F(WeaveQLExecution, W42_G_RuntimeGroups)
        {
            write("WITH RECURSIVE seq(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM seq WHERE i<10000) "
                  "INSERT INTO events SELECT zeroblob(16),i,1,1,i,0,i,i,'host','app',23,42,2,'tag','msg','raw',"
                  "X'',NULL,i FROM seq; UPDATE database_state SET last_ingestion_id=10000");
            auto db = reader({100,8*1024*1024,1024,10000});
            auto* raw = SQLiteReaderTestAccess::connection(db);
            sqlite3_limit(raw,SQLITE_LIMIT_VARIABLE_NUMBER,17);
            int statements{};
            ASSERT_EQ(sqlite3_trace_v2(raw,SQLITE_TRACE_STMT,[](unsigned,void* context,void*,void* sql) {
                if (std::string_view(static_cast<const char*>(sql)).starts_with("WITH requested"))
                    ++*static_cast<int*>(context);
                return 0;
            },&statements),SQLITE_OK);
            for (int count : {1,10,100,1000,10000}) {
                Ids input;
                for (int i=0; i<count; ++i)
                    input.push_back(1 + i*97 % count);
                statements = 0;
                const auto batch = db.get_events(input);
                ASSERT_EQ(batch.results.size(),input.size());
                EXPECT_EQ(statements,(count+16)/17);
                for (std::size_t i=0; i<input.size(); ++i) {
                    ASSERT_TRUE(batch.results[i].event);
                    ASSERT_EQ(batch.results[i].event->counter,input[i]);
                }
                idle(db);
            }
            sqlite3_trace_v2(raw,0,nullptr,nullptr);
            const auto plan = daemon::Sql(file).plan(layout::event_lookup(17).c_str());
            RecordProperty("group_plan",plan);
            EXPECT_NE(plan.find("INTEGER PRIMARY KEY"),plan.npos);
            EXPECT_EQ(plan.find("SCAN m "),plan.npos);
        }

        TEST_F(WeaveQLExecution, W42_H_RetentionBetweenReads)
        {
            for (auto id : {10,20,30})
                append(id);
            auto db = reader();
            const auto selected = pull(db,all,InitialRequest{3});
            write("DELETE FROM events WHERE ingestion_id=20");
            const auto batch = db.get_events(ids(selected));
            ASSERT_EQ(batch.results.size(),3u);
            EXPECT_EQ(batch.results[0].event->counter,10);
            EXPECT_FALSE(batch.results[1].event);
            EXPECT_EQ(batch.results[2].event->counter,30);
            write("DELETE FROM events WHERE ingestion_id=30");
            EXPECT_FALSE(db.get_events(Ids{30}).results.at(0).event);
            expect_error(Error::not_found,[&] { (void)db.read_attachment({30,0,1}); });
            EXPECT_EQ(batch.results[2].event->counter,30);
            EXPECT_EQ(selected.start.origin.history,30);
            EXPECT_EQ(ids(selected),(Ids{10,20,30}));
            idle(db);
        }

        TEST_F(WeaveQLExecution, W42_J_EmptyAndFailedRetrieval)
        {
            append(1);
            auto db = reader();
            auto* raw = SQLiteReaderTestAccess::connection(db);
            ASSERT_EQ(sqlite3_set_authorizer(raw,[](void*,int,const char*,const char*,const char*,const char*) {
                return SQLITE_DENY;
            },nullptr),SQLITE_OK);
            EXPECT_TRUE(db.get_events({}).results.empty());
            expect_error(Error::invalid_request,[&] { (void)db.get_events(Ids{1,0}); });
            expect_error(Error::transaction,[&] { (void)db.get_events(Ids{1}); });
            sqlite3_set_authorizer(raw,nullptr,nullptr);
            idle(db);
            const auto limit = sqlite3_limit(raw,SQLITE_LIMIT_VARIABLE_NUMBER,0);
            expect_error(Error::preparation,[&] { (void)db.get_events(Ids{1}); });
            idle(db);
            sqlite3_limit(raw,SQLITE_LIMIT_VARIABLE_NUMBER,limit);
            EXPECT_FALSE(db.get_events(Ids{2}).results.at(0).event);
            idle(db);
        }

        TEST_F(WeaveQLExecution, A_EmptyAndOwnedFields)
        {
            auto db = reader();
            const auto empty = pull(db, all, InitialRequest{4});
            EXPECT_TRUE(empty.entries.empty());
            EXPECT_EQ(empty.start.origin.history, 0);
            EXPECT_EQ(empty.start.origin.clock.now, time);
            append(5, 40, 7);
            write("UPDATE events SET counter=101, message=CAST(X'4100CEB2' AS TEXT), hostname='', tag=''");
            const auto saved = [&] {
                auto other = reader();
                auto chunk = pull(other, program(op(equal, Field::blob,
                    Value{Binary{std::byte{0}, std::byte{1}, std::byte{255}}})), InitialRequest{4});
                EXPECT_EQ(ids(chunk), Ids{5});
                auto data = other.get_events(ids(chunk));
                append(9);
                EXPECT_EQ(ids(pull(other, all, InitialRequest{4})), (Ids{5,9}));
                return data;
            }();
            const RetrievedEvent event{5, {0x0102030405060708, 0x1112131415161718}, 101, 0xffffffff, 3,
                Timestamp{47}, Timestamp{38}, Duration{2}, Timestamp{40}, "", "app", 23, 42, Severity::system,
                "", std::string("A\0\xce\xb2", 4), {"raw", 3}};
            write("DELETE FROM events");
            EXPECT_EQ(*saved.results.at(0).event, event);
            EXPECT_EQ(pull(db, all, InitialRequest{1}).start.origin.history, 9);
        }

        TEST_F(WeaveQLExecution, B_ExactBytesLookaheadAndOversizedRows)
        {
            for (int i = 1; i <= 6; ++i)
                append(i);
            const auto bytes = sizeof(RetrievedEvent) + 16; // host, app, tag, msg, raw
            auto exact = reader({2, 2 * bytes});
            auto chunk = pull(exact, all, InitialRequest{1'000'000});
            EXPECT_EQ(ids(chunk), (Ids{1,2}));
            EXPECT_EQ(exact.get_events(ids(chunk)).bytes, 2 * bytes);
            EXPECT_EQ(chunk.next->remaining, 999998u);
            auto small = reader({10, 2 * bytes - 1});
            expect_error(Error::request_limit, [&] { (void)small.get_events(ids(chunk)); });
            write("UPDATE events SET message=printf('%.*c',8192,'x') WHERE ingestion_id IN (3,4);"
                  "UPDATE events SET blob=zeroblob(4194304) WHERE ingestion_id=5");
            auto limited = reader({5, 3 * bytes});
            chunk = pull(limited, all, InitialRequest{huge});
            EXPECT_EQ(ids(chunk), (Ids{1,2,3,4,5}));
            EXPECT_EQ(ids(pull(limited,all,chunk.next.value())),Ids{6});
            expect_error(Error::request_limit, [&] { (void)limited.get_events(ids(chunk)); });
            for (const auto id : {3,4}) {
                const auto one = limited.get_events(Ids{id});
                EXPECT_EQ(one.results.at(0).event->message, std::string(8192, 'x'));
                EXPECT_EQ(one.bytes, bytes - 3 + 8192);
                RecordProperty("oversize_bytes", std::to_string(one.bytes));
            }
            const auto tail = limited.get_events(Ids{5,6});
            EXPECT_EQ(tail.results.at(0).event->attachment.size, 4194304u);
            EXPECT_EQ(tail.bytes, 2 * bytes);
            RecordProperty("ordinary_bytes", std::to_string(bytes));
        }

        TEST_F(WeaveQLExecution, B_CountBoundariesAndLargeLimits)
        {
            for (int i = 1; i <= 3; ++i)
                append(i);
            auto db = reader({2});
            const auto first = pull(db, all, InitialRequest{huge});
            EXPECT_EQ(ids(first), (Ids{1,2}));
            EXPECT_EQ(first.status, more_in_page);
            EXPECT_EQ(first.next->remaining, huge - 2);
            const auto final = pull(db, all, first.next.value());
            EXPECT_EQ(ids(final), Ids{3});
            EXPECT_EQ(final.status, exhausted);
            write("DELETE FROM events WHERE ingestion_id=3");
            EXPECT_EQ(pull(db, all, InitialRequest{2}).status, exhausted);
            constexpr auto maximum = std::numeric_limits<std::size_t>::max();
            auto large = reader({maximum, maximum, maximum});
            EXPECT_EQ(ids(pull(large, all, InitialRequest{huge})), (Ids{1,2}));
            auto tiny = reader({1, 1});
            EXPECT_EQ(ids(pull(tiny, all, InitialRequest{3})), Ids{1});
        }

        TEST_F(WeaveQLExecution, C_BidirectionalHistory)
        {
            append(1, 40);
            append(3, 2);
            append(7, 2);
            append(8, 30);
            auto db = reader({1});
            const auto bounded = program(op(equal, op(count, subquery({})), Value{4}));
            const auto first = pull(db, bounded, InitialRequest{2});
            const auto origin = first.start.origin;
            EXPECT_EQ(ids(first), Ids{1});
            EXPECT_EQ(first.status, more_in_page);
            append(10, 1);
            const auto second = pull(db, bounded, first.next.value());
            EXPECT_EQ(ids(second), Ids{3});
            EXPECT_EQ(second.status, more_pages);
            EXPECT_EQ(second.next->remaining, 2u);
            EXPECT_EQ(ids(pull(db, bounded, second.next.value())), Ids{7});
            EXPECT_EQ(ids(pull(db, all, HistoryRequest{origin, 2, 7, desc})), Ids{3});
            EXPECT_EQ(ids(pull(db, all, HistoryRequest{origin, 2, 7})), Ids{8});
            const auto backward = pull(db, all, InitialRequest{2, desc});
            EXPECT_EQ(ids(backward), Ids{10});
            EXPECT_EQ(ids(pull(db, all, backward.next.value())), Ids{8});
            write("DELETE FROM events WHERE ingestion_id IN (3,7)");
            EXPECT_EQ(ids(pull(db, all, first.next.value())), Ids{8});
            EXPECT_TRUE(pull(db, bounded, first.next.value()).entries.empty());
            const auto empty = pull(db, all, HistoryRequest{origin, 3, 8});
            EXPECT_TRUE(empty.entries.empty());
            EXPECT_EQ(ids(pull(db, all, HistoryRequest{empty.start.origin, 1, 8, desc})), Ids{1});
        }

        TEST_F(WeaveQLExecution, D_IntervalsAcrossPagesAndRetries)
        {
            auto db = reader({1});
            const auto origin = pull(db, all, InitialRequest{10}).start.origin;
            EXPECT_EQ(pull(db, all, IncrementRequest{origin, 2, 0}).completed_through(), 0);
            append(1);
            const auto initial = pull(db, all, IncrementRequest{origin, 2, 0});
            EXPECT_EQ(ids(initial), Ids{1});
            EXPECT_EQ(initial.completed_through(), 1);
            const auto earlier = subquery({.predicate = op(equal, Field::counter, Value{1})});
            const auto query = program(op(in, Field::pid, field_of(earlier, Field::pid)));
            for (int i = 2; i <= 5; ++i)
                append(i);
            auto chunk = pull(db, query, IncrementRequest{origin, 2, 1});
            EXPECT_EQ(ids(chunk), Ids{2});
            EXPECT_FALSE(chunk.completed_through());
            EXPECT_EQ(std::get<IncrementalPage>(chunk.next->page).continuation, 2);
            append(6);
            const auto retry = chunk.next.value();
            chunk = pull(db, query, retry);
            EXPECT_EQ(ids(chunk), Ids{3});
            EXPECT_EQ(chunk.status, more_pages);
            EXPECT_FALSE(chunk.completed_through());
            EXPECT_EQ(ids(pull(db, query, retry)), Ids{3});
            EXPECT_EQ(ids(pull(db, query, chunk.start)), Ids{3});
            EXPECT_EQ(std::get<IncrementalPage>(chunk.next->page).upper, 5);
            write("DELETE FROM events WHERE ingestion_id=4");
            chunk = pull(db, query, chunk.next.value());
            EXPECT_EQ(ids(chunk), Ids{5});
            EXPECT_EQ(chunk.completed_through(), 5);
            EXPECT_EQ(ids(pull(db, query, IncrementRequest{origin, 2, 5})), Ids{6});
            EXPECT_TRUE(pull(db, all, HistoryRequest{origin, 10}).entries.empty());
            const auto none = pull(db, program(Value{false}), IncrementRequest{origin, 2, 1});
            EXPECT_TRUE(none.entries.empty());
            EXPECT_EQ(none.completed_through(), 6);
        }

        TEST_F(WeaveQLExecution, D_MaximumCoordinatesAndCountStop)
        {
            append(high - 2);
            auto db = reader({1, 1});
            const auto origin = pull(db, all, InitialRequest{2}).start.origin;
            append(high - 1);
            append(high);
            auto part = pull(db, all, IncrementRequest{origin, huge, high - 2});
            EXPECT_EQ(ids(part), Ids{high - 1});
            EXPECT_EQ(std::get<IncrementalPage>(part.next->page).continuation, high - 1);
            part = pull(db, all, part.next.value());
            EXPECT_EQ(ids(part), Ids{high});
            EXPECT_EQ(part.completed_through(), high);
            EXPECT_EQ(pull(db, all, IncrementRequest{origin, 2, high}).completed_through(), high);
        }

        TEST_F(WeaveQLExecution, E_OneClockAcrossQueriesAndSearch)
        {
            append(1, 10 * hour);
            append(2, 11 * hour);
            append(3, 12 * hour);
            const Program input{.bindings = {{"end", Variable{"NOW"}}, {"alias", Variable{"end"}},
                {"start", op(subtract, Variable{"alias"}, Value{Duration{hour}})}},
                .query = {op(logical_and, ComparisonChain{{Variable{"start"}, Field::time, Variable{"alias"}},
                                                         {less_equal, less_equal}},
                    op(exists, subquery({.predicate = op(equal, Field::time, Variable{"NOW"})})))}};
            auto search = SemanticAnalyzer::analyze_search(input, op(equal, Field::time, Variable{"NOW"}));
            auto& primary = search.program();
            auto db = reader({1});
            const auto original = pull(db, primary, InitialRequest{10});
            const auto origin = original.start.origin;
            EXPECT_EQ(origin.clock.now, Timestamp{12 * hour});
            EXPECT_EQ(ids(original), Ids{2});
            time = {13 * hour};
            append(4, 11 * hour + hour / 2);
            append(5, 12 * hour);
            EXPECT_EQ(ids(pull(db, primary, original.next.value())), Ids{3});
            EXPECT_EQ(ids(pull(db, search, HistoryRequest{origin, 1, 2})), Ids{3});
            auto update = pull(db, primary, IncrementRequest{origin, 5, 3});
            EXPECT_EQ(ids(update), Ids{4});
            time = {15 * hour};
            append(6, 14 * hour);
            append(7, 11 * hour);
            append(8, 15 * hour);
            EXPECT_EQ(ids(pull(db, primary, update.next.value())), Ids{5});
            update = pull(db, primary, update.next.value());
            EXPECT_EQ(update.completed_through(), 5);
            update = pull(db, primary, IncrementRequest{origin, 5, 5});
            EXPECT_EQ(ids(update), Ids{7});
            EXPECT_EQ(update.completed_through(), 8);
            EXPECT_EQ(update.start.origin.clock.now, origin.clock.now);
            EXPECT_EQ(ids(pull(db, primary, original.start)), Ids{2});
            EXPECT_EQ(samples, 1);
            const auto fresh = pull(db, primary, InitialRequest{10});
            EXPECT_EQ(fresh.start.origin.clock.now, time);
            EXPECT_EQ(ids(fresh), Ids{6});
            EXPECT_EQ(samples, 2);
        }

        TEST_F(WeaveQLExecution, F_SearchPreservesScope)
        {
            append(1, 10);
            append(3, 20, 4);
            append(6, 50);
            append(9, 30, 6);
            const Program input{.bindings = {{"level", NamedConstant{"error"}}},
                .query = {op(logical_and, since(), op(equal, op(count, subquery({})), Value{4}))}};
            const auto errors = SemanticAnalyzer::analyze_search(input,
                op(greater_equal, Field::severity, Variable{"level"}));
            const auto named = SemanticAnalyzer::analyze_search(input,
                op(logical_and, op(equal, Field::process, Value{"app"}), op(equal, Field::tag, Value{"tag"}),
                   op(less, Field::time, Value{Timestamp{40}})));
            auto db = reader();
            const auto origin = pull(db, errors.program(), InitialRequest{4}).start.origin;
            append(11, 15, 7);
            EXPECT_EQ(ids(pull(db, errors, HistoryRequest{origin, 1, 1})), Ids{3});
            EXPECT_EQ(ids(pull(db, errors, HistoryRequest{origin, 1, 9, desc})), Ids{3});
            EXPECT_EQ(ids(pull(db, named, HistoryRequest{origin, 1, 3})), Ids{9});
            EXPECT_EQ(ids(pull(db, named.program(), HistoryRequest{origin, 2, 3})), (Ids{6,9}));
            EXPECT_TRUE(pull(db, errors, HistoryRequest{origin, 1, 9}).entries.empty());
        }

        TEST_F(WeaveQLExecution, G_IndividualEventsAndIndex)
        {
            append(1);
            append(7);
            write("UPDATE events SET blob=zeroblob(4194304) WHERE ingestion_id=7");
            auto db = reader({1});
            const auto page = pull(db, all, InitialRequest{2});
            QueryExecutor& executor = db;
            const auto one = executor.get_events(ids(page));
            EXPECT_EQ(one.results.front().event->ingestion_id, 1);
            const auto last = executor.get_events(Ids{7});
            EXPECT_EQ(last.results.front().event->attachment, (AttachmentInfo{"raw", 4194304}));
            idle(db);
            const auto next = pull(db, all, page.next.value());
            const auto data = executor.get_events(ids(next));
            EXPECT_EQ(*data.results.at(0).event, *last.results.at(0).event);
            write("DELETE FROM events WHERE ingestion_id=1");
            for (const auto id : {1,2})
                EXPECT_FALSE(executor.get_events(Ids{id}).results.at(0).event);
            for (const auto id : {0,-1})
                expect_error(Error::invalid_request, [&] { (void)executor.get_events(Ids{id}); });
            idle(db);
            const auto plan = daemon::Sql(file).plan(layout::event_lookup(1).c_str());
            RecordProperty("event_lookup", plan);
            EXPECT_NE(plan.find("INTEGER PRIMARY KEY"), plan.npos);
        }

        TEST_F(WeaveQLExecution, H_RangesAndMetadata)
        {
            append(1);
            append(2);
            append(3);
            write("UPDATE events SET blob=X'' WHERE ingestion_id=1;"
                  "UPDATE events SET blob=X'FF' WHERE ingestion_id=2");
            auto db = reader();
            const auto empty = db.read_attachment({1, 0, huge});
            EXPECT_EQ(empty.total_size, 0u);
            EXPECT_FALSE(empty.has_more());
            EXPECT_TRUE(empty.data.empty());
            EXPECT_EQ(db.read_attachment({2, 0, huge}).data, Binary{std::byte{255}});
            const Binary content{std::byte{0}, std::byte{1}, std::byte{255}};
            EXPECT_EQ(db.read_attachment({3, 0, 3}).data, content);
            EXPECT_EQ(db.read_attachment({3, 0, 1}).data, Binary{std::byte{0}});
            EXPECT_EQ(db.read_attachment({3, 1, 1}).data, Binary{std::byte{1}});
            EXPECT_EQ(db.read_attachment({3, 2, huge}).data, Binary{std::byte{255}});
            const auto end = db.read_attachment({3, 3, 123});
            EXPECT_FALSE(end.has_more());
            EXPECT_TRUE(end.data.empty());
            const auto zero = db.read_attachment({3, 1, 0});
            EXPECT_TRUE(zero.has_more());
            EXPECT_EQ(zero.total_size, 3u);
            EXPECT_EQ(zero.offset, 1u);
            EXPECT_TRUE(zero.data.empty());
            expect_error(Error::invalid_range, [&] { (void)db.read_attachment({3, 4, 0}); });
            expect_error(Error::invalid_range, [&] { (void)db.read_attachment({3, huge, huge}); });
            expect_error(Error::not_found, [&] { (void)db.read_attachment({4, 0, 1}); });
            expect_error(Error::invalid_request, [&] { (void)db.read_attachment({0, 0, 1}); });
            idle(db);
            const auto plan = daemon::Sql(file).plan(layout::attachment_lookup);
            RecordProperty("attachment_lookup", plan);
            EXPECT_NE(plan.find("INTEGER PRIMARY KEY"), plan.npos);
        }

        TEST_F(WeaveQLExecution, H_ReassembleAndRetain)
        {
            append(1);
            auto db = reader({1, 1024, 4096});
            const auto original = pull(db, all, InitialRequest{3});
            append(2);
            append(3);
            const auto increment = pull(db, all, IncrementRequest{original.start.origin, 10, 1});
            Binary expected;
            std::string hex;
            constexpr std::string_view digits = "0123456789ABCDEF";
            for (unsigned i = 0; i < 65539; ++i) {
                const auto b = (i * 31 + i / 256) & 255;
                expected.push_back(static_cast<std::byte>(b));
                hex += digits[b >> 4];
                hex += digits[b & 15];
            }
            write("UPDATE events SET blob=X'" + hex + "' WHERE ingestion_id=1");
            Binary result;
            for (std::size_t offset = 0; offset < expected.size(); offset += 4096) {
                const auto bytes = db.read_attachment({1, offset, huge});
                idle(db);
                EXPECT_EQ(bytes.offset, offset);
                EXPECT_EQ(bytes.total_size, expected.size());
                EXPECT_EQ(bytes.data.size(), std::min<std::size_t>(4096, expected.size() - offset));
                EXPECT_EQ(bytes.has_more(), offset + bytes.data.size() < expected.size());
                result.insert(result.end(), bytes.data.begin(), bytes.data.end());
            }
            EXPECT_EQ(result, expected);
            const auto saved = reader().read_attachment({1, 65536, 3});
            EXPECT_EQ(saved.data, db.read_attachment({1, 65536, huge}).data);
            EXPECT_EQ(ids(pull(db, all, original.start)), Ids{1});
            EXPECT_EQ(ids(pull(db, all, increment.next.value())), Ids{3});
            write("DELETE FROM events WHERE ingestion_id=1");
            expect_error(Error::not_found, [&] { (void)db.read_attachment({1, 4096, 3}); });
            EXPECT_EQ(saved.data, Binary(expected.end() - 3, expected.end()));
            idle(db);
        }

        TEST_F(WeaveQLExecution, I_ReadTransactionsAndStatementCounts)
        {
            append(1);
            append(2);
            auto db = reader({1});
            auto other = reader();
            idle(db);
            int count{};
            auto* handle = SQLiteReaderTestAccess::connection(db);
            ASSERT_EQ(sqlite3_trace_v2(handle, SQLITE_TRACE_STMT, [](unsigned, void* context, void*, void*) {
                ++*static_cast<int*>(context);
                return 0;
            }, &count), SQLITE_OK);
            const auto held = pull(db, all, InitialRequest{2});
            EXPECT_EQ(count, 4); // BEGIN, watermark, SELECT, COMMIT.
            count = 0;
            append(3);
            EXPECT_EQ(ids(pull(db, all, held.next.value())), Ids{2});
            EXPECT_EQ(count, 3);
            count = 0;
            EXPECT_EQ(ids(pull(db, all, IncrementRequest{held.start.origin, 2, 2})), Ids{3});
            EXPECT_EQ(count, 4);
            count = 0;
            EXPECT_EQ(db.get_events(Ids{1}).results.front().ingestion_id, 1);
            idle(db);
            EXPECT_EQ(count, 3);
            count = 0;
            EXPECT_EQ(db.read_attachment({1, 0, 2}).data.size(), 2u);
            idle(db);
            EXPECT_EQ(count, 3);
            sqlite3_trace_v2(handle, 0, nullptr, nullptr);
            EXPECT_EQ(ids(held), Ids{1});
            EXPECT_EQ(ids(pull(other, all, InitialRequest{4})), (Ids{1,2,3}));
        }

        TEST_F(WeaveQLExecution, I_SameSnapshotWhileSampling)
        {
            append(1);
            auto other = reader();
            SQLiteQueryExecutor db(file, {}, [&] {
                auto* handle = SQLiteReaderTestAccess::connection(db);
                EXPECT_EQ(sqlite3_txn_state(handle, "main"), SQLITE_TXN_READ);
                EXPECT_FALSE(sqlite3_get_autocommit(handle));
                write("DELETE FROM events WHERE ingestion_id=1");
                append(2);
                EXPECT_EQ(ids(pull(other, all, InitialRequest{4})), Ids{2});
                return time;
            });
            const auto held = pull(db, all, InitialRequest{2});
            EXPECT_EQ(ids(held), Ids{1});
            EXPECT_EQ(held.start.origin.history, 1);
            EXPECT_TRUE(pull(db, all, held.start).entries.empty());
            EXPECT_EQ(ids(held), Ids{1});
        }

        TEST_F(WeaveQLExecution, J_ValidationAndRetry)
        {
            for (auto limits : {ChunkLimits{0}, ChunkLimits{1, 0}, ChunkLimits{1, 1, 0}, ChunkLimits{1, 1, 1, 0}})
                expect_error(Error::invalid_limits, [&] { (void)reader(limits); });
            append(1);
            append(2);
            auto db = reader();
            const auto origin = pull(db, all, InitialRequest{1}).start.origin;
            const auto reject = [&](Error code, const QueryRequest& request) {
                expect_error(code, [&] { (void)db.execute(all, request); });
                idle(db);
            };
            reject(Error::invalid_request, InitialRequest{0});
            reject(Error::invalid_continuation, HistoryRequest{origin, 1, 3});
            reject(Error::invalid_continuation, HistoryRequest{origin, 1, -1});
            reject(Error::invalid_continuation, IncrementRequest{origin, 1, 1});
            reject(Error::invalid_continuation, IncrementRequest{origin, 1, 3});
            reject(Error::invalid_continuation, Continuation{origin, 1, 0, HistoricalPage{2}});
            reject(Error::invalid_continuation, Continuation{origin, 1, 2, HistoricalPage{2}});
            reject(Error::invalid_continuation, Continuation{origin, 1, 1, HistoricalPage{3}});
            reject(Error::invalid_continuation, Continuation{origin, 1, 1, IncrementalPage{2, 3, 4}});
            const auto bad = program(op(exists, subquery({.limit = huge})));
            expect_error(Error::generation, [&] { (void)db.execute(bad, InitialRequest{2}); });
            idle(db);
            write("UPDATE events SET tid=0 WHERE ingestion_id=1");
            const auto overflow = program(op(greater, op(sum, op(list, Value{high}, Field::tid)), Value{0}));
            expect_error(Error::evaluation, [&] { (void)db.execute(overflow, InitialRequest{2}); });
            idle(db);
            EXPECT_EQ(ids(pull(db, all, InitialRequest{2})), (Ids{1,2}));
            write("UPDATE events SET record_crc=-1 WHERE ingestion_id=2");
            EXPECT_EQ(ids(pull(db, all, InitialRequest{2})), (Ids{1,2}));
            expect_error(Error::representation, [&] { (void)db.get_events(Ids{1,2}); });
            idle(db);
            write("UPDATE events SET record_crc=0");
            EXPECT_EQ(ids(pull(db, all, InitialRequest{2})), (Ids{1,2}));
        }

        TEST_F(WeaveQLExecution, J_ReadOnlySchemaAndContention)
        {
            const auto missing = directory / "missing.db";
            expect_error(Error::unavailable, [&] { SQLiteQueryExecutor invalid(missing); });
            EXPECT_FALSE(fs::exists(missing));
            {
                daemon::Sql writer(file);
                writer.exec("PRAGMA locking_mode=EXCLUSIVE; BEGIN EXCLUSIVE; UPDATE database_state SET last_ingestion_id=1");
                expect_error(Error::contention, [&] { (void)reader(); });
                writer.exec("ROLLBACK");
            }
            {
                auto db = reader();
                idle(db);
            }
            write("PRAGMA user_version=2");
            const auto bytes = [&] {
                std::ifstream input(file, std::ios::binary);
                return std::string(std::istreambuf_iterator<char>(input), {});
            };
            const auto original = bytes();
            ASSERT_FALSE(original.empty());
            expect_error(Error::incompatible_schema, [&] { (void)reader(); });
            EXPECT_EQ(bytes(), original);
            write("PRAGMA user_version=5; DROP INDEX events_cover");
            expect_error(Error::incompatible_schema, [&] { (void)reader(); });
        }

        TEST_F(WeaveQLExecution, D_EmptyAfterRetentionAndChangedNestedResult)
        {
            append(1, 40);
            append(4, 30);
            const auto earliest = op(min, field_of(subquery({}), Field::time));
            const auto matches = program(op(greater, Field::time, earliest));
            auto db = reader({1});
            const auto original = pull(db, matches, InitialRequest{4});
            EXPECT_EQ(ids(original), Ids{1});
            append(8, 20);
            append(9, 50);
            append(11, 60);
            const auto part = pull(db, matches, IncrementRequest{original.start.origin, 4, 4});
            // ID 4 now satisfies the predicate but belongs to the prior history.
            EXPECT_EQ(ids(part), Ids{9});
            EXPECT_EQ(std::get<IncrementalPage>(part.next->page).continuation, 9);
            write("DELETE FROM events WHERE ingestion_id=11");
            const auto end = pull(db, matches, part.next.value());
            EXPECT_TRUE(end.entries.empty());
            EXPECT_EQ(end.completed_through(), 11);
            append(12, 1);
            EXPECT_EQ(ids(pull(db, matches, HistoryRequest{original.start.origin, 3})), Ids{1});
            EXPECT_TRUE(pull(db, matches, IncrementRequest{original.start.origin, 3, 11}).entries.empty());
        }

        TEST_F(WeaveQLExecution, E_OpenUpperBoundDoesNotMoveLowerBound)
        {
            const auto lower = SemanticAnalyzer::analyze({.query = {
                op(greater_equal, Field::time, op(subtract, Variable{"NOW"}, Value{Duration{hour}}))}});
            auto db = reader();
            const auto initial = pull(db, lower, InitialRequest{5});
            time = {15 * hour};
            append(1, 11 * hour - 1);
            append(2, 11 * hour);
            append(3, 14 * hour);
            EXPECT_EQ(ids(pull(db, lower, IncrementRequest{initial.start.origin, 5, 0})), (Ids{2,3}));
            EXPECT_EQ(samples, 1);
        }

        TEST_F(WeaveQLExecution, J_PreparationAndBindingRecovery)
        {
            append(1);
            auto db = reader();
            auto* handle = SQLiteReaderTestAccess::connection(db);
            const auto size = sqlite3_limit(handle, SQLITE_LIMIT_VARIABLE_NUMBER, 1);
            expect_error(Error::preparation, [&] { (void)db.execute(all, InitialRequest{1}); });
            idle(db);
            sqlite3_limit(handle, SQLITE_LIMIT_VARIABLE_NUMBER, size);

            // A bound text value exceeds the connection's temporary resource limit.
            const auto filter = program(op(equal, Field::message, Value{std::string(4096, 'a')}));
            const auto length = sqlite3_limit(handle, SQLITE_LIMIT_LENGTH, 2048);
            expect_error(Error::resource, [&] { (void)db.execute(filter, InitialRequest{1}); });
            idle(db);
            sqlite3_limit(handle, SQLITE_LIMIT_LENGTH, length);
            EXPECT_EQ(ids(pull(db, all, InitialRequest{1})), Ids{1});
        }

        TEST_F(WeaveQLExecution, J_FailedCommitReleasesReader)
        {
            append(1);
            auto db = reader();
            auto* handle = SQLiteReaderTestAccess::connection(db);
            ASSERT_EQ(sqlite3_set_authorizer(handle, [](void*, int op, const char* verb,
                                                       const char*, const char*, const char*) {
                return op == SQLITE_TRANSACTION && std::string_view(verb) == "COMMIT" ? SQLITE_DENY : SQLITE_OK;
            }, nullptr), SQLITE_OK);
            expect_error(Error::transaction, [&] { (void)db.execute(all, InitialRequest{2}); });
            idle(db);
            sqlite3_set_authorizer(handle, nullptr, nullptr);
            EXPECT_EQ(ids(pull(db, all, InitialRequest{2})), Ids{1});
        }

        class MetadataLimit {
        public:
            explicit MetadataLimit(SQLiteQueryExecutor& reader)
                : db_(SQLiteReaderTestAccess::connection(reader)),
                  previous_(sqlite3_limit(db_, SQLITE_LIMIT_LENGTH, 64 * 1024)) {}

            ~MetadataLimit() { sqlite3_limit(db_, SQLITE_LIMIT_LENGTH, previous_); }

        private:
            sqlite3* db_;
            int previous_;
        };

        TEST_F(WeaveQLExecution, W31_A_ReducedEventAndField_W42_I)
        {
            for (int i = 1; i <= 5; ++i)
                append(i);
            write("UPDATE events SET pid=ingestion_id, blob=zeroblob(4194304)");
            auto db = reader();
            const MetadataLimit limit(db);
            const auto events = subquery({});
            const auto run = [&](Expression pid) {
                return ids(pull(db, program(op(equal, Field::pid, std::move(pid))), InitialRequest{10}));
            };
            const auto ordinary = pull(db, all, InitialRequest{10});
            EXPECT_EQ(ids(ordinary), (Ids{1,2,3,4,5}));
            EXPECT_EQ(db.get_events(ids(ordinary)).results.front().event->attachment.size, 4194304u);
            for (auto end : {first, last}) {
                const auto projected = run(op(end, field_of(events, Field::pid)));
                EXPECT_EQ(projected, Ids{end == first ? 1 : 5});
                EXPECT_EQ(run(field_of(op(end, events), Field::pid)), projected);
            }
        }

        TEST_F(WeaveQLExecution, W31_A_MetadataAndCardinality)
        {
            append(1, 30);
            append(2, 10, 4);
            write("UPDATE events SET blob=zeroblob(1048576)");
            auto db = reader();
            const MetadataLimit limit(db);
            const auto events = subquery({});
            const auto one = subquery({.predicate = op(equal, Field::counter, Value{2})});
            const auto none = subquery({.limit = 0});
            const auto match = [&](Expression predicate) {
                return ids(pull(db, program(std::move(predicate)), InitialRequest{10}));
            };
            for (auto field : {Field::storage_id, Field::counter, Field::record_crc, Field::ring, Field::received_ns,
                               Field::time_base, Field::monotonic_ns, Field::time, Field::hostname, Field::process,
                               Field::pid, Field::tid, Field::severity, Field::tag, Field::message, Field::format}) {
                SCOPED_TRACE(static_cast<int>(field));
                EXPECT_EQ(match(op(logical_and, op(equal, Field::counter, Value{1}),
                                   op(equal, field, field_of(op(first, events), field)))), Ids{1});
            }
            EXPECT_EQ(match(op(equal, Field::severity, field_of(op(last, events), Field::severity))), Ids{2});
            EXPECT_EQ(match(op(equal, Field::time, field_of(op(single, one), Field::time))), Ids{2});
            EXPECT_EQ(match(op(is_null, op(single, op(length, field_of(events, Field::blob))))), (Ids{1,2}));
            EXPECT_EQ(match(op(equal, op(length, field_of(op(single, one), Field::blob)), Value{1048576})), (Ids{1,2}));
            for (const auto& absent : {op(first, none), op(last, none), op(single, events), op(single, none)}) {
                EXPECT_EQ(match(op(logical_and, op(is_null, absent), op(is_null, field_of(absent, Field::pid)),
                                   op(is_null, op(length, field_of(absent, Field::blob))))), (Ids{1,2}));
            }
        }

        TEST_F(WeaveQLExecution, W31_B_OrderedAliasesAndPredicates)
        {
            append(1, 40);
            append(2, 20, 4);
            append(3, 20, 4);
            append(4, 20, 2);
            write("UPDATE events SET pid=ingestion_id, blob=zeroblob(1048576)");
            auto db = reader();
            const MetadataLimit limit(db);
            const auto events = subquery({.order_by = {{Field::time}, {Field::severity, desc}}, .limit = 2});
            const Variable a{"a"}, b{"b"}, c{"c"};
            const auto candidates = subquery({
                .predicate = op(equal, Field::pid, field_of(b, Field::pid)),
                .order_by = {{field_of(c, Field::time)}, {Field::counter}}, .limit = 1});
            const auto predicate = op(logical_and, since(), op(is_not_null, a), op(is_not_null, c),
                op(equal, op(tuple, field_of(a, Field::pid), field_of(b, Field::hostname), field_of(b, Field::severity)),
                          op(tuple, Value{2}, Value{"host"}, NamedConstant{"error"})),
                op(equal, op(tuple, field_of(c, Field::pid), field_of(c, Field::time)),
                          op(tuple, Value{3}, Value{Timestamp{20}})),
                op(equal, field_of(op(first, op(list, b, c)), Field::pid), field_of(a, Field::pid)),
                op(equal, op(count, events), Value{2}), op(exists, candidates),
                op(in, Field::pid, field_of(events, Field::pid)),
                op(equal, Field::pid, field_of(op(single, candidates), Field::pid)));
            const auto input = SemanticAnalyzer::analyze({
                .bindings = {{"events", events}, {"copy", Variable{"events"}}, {"a", op(first, Variable{"copy"})},
                             {"other", a}, {"b", Variable{"other"}}, {"c", op(last, events)}},
                .query = {predicate}});
            EXPECT_EQ(ids(pull(db, input, InitialRequest{10})), Ids{2});
        }

        TEST_F(WeaveQLExecution, W31_C_LengthAndBinaryValues)
        {
            for (int i = 1; i <= 5; ++i)
                append(i);
            write("UPDATE events SET blob=zeroblob(CASE ingestion_id WHEN 1 THEN 0 WHEN 3 THEN 65536 "
                  "WHEN 4 THEN 1048576 ELSE 4194304 END) WHERE ingestion_id<>2");
            auto db = reader();
            const auto events = subquery({.order_by = {{Field::counter, desc}}, .limit = 3});
            const auto first_blob = field_of(op(first, events), Field::blob);
            const auto blobs = field_of(events, Field::blob);
            const auto small = subquery({.predicate = op(equal, Field::counter, Value{2})});
            {
                const MetadataLimit limit(db);
                const auto input = SemanticAnalyzer::analyze({
                    .bindings = {{"bytes", first_blob}, {"alias", Variable{"bytes"}}, {"values", blobs}},
                    .query = {op(logical_and, since(),
                        op(equal, field_of(op(first, events), Field::format), Value{"raw"}),
                        op(equal, op(length, Variable{"alias"}), Value{4194304}),
                        op(equal, op(length, op(last, op(list, Value{nullptr}, first_blob))), Value{4194304}),
                        op(equal, op(length, field_of(op(last, events), Field::blob)), Value{65536}),
                        op(equal, op(length, op(first, Variable{"values"})), Value{4194304}),
                        op(equal, op(length, op(last, blobs)), Value{65536}),
                        op(equal, op(length, op(single, field_of(small, Field::blob))), Value{3}),
                        op(is_not_null, first_blob),
                        op(in, Value{1048576}, op(length, blobs)),
                        op(exists, subquery({.predicate = op(equal, op(length, Field::blob), Value{4194304})})))}});
                const auto chunk = pull(db, input, InitialRequest{10});
                EXPECT_EQ(ids(chunk), (Ids{1,2,3,4,5}));
                const std::array sizes{0u, 3u, 65536u, 1048576u, 4194304u};
                const auto data = db.get_events(ids(chunk));
                for (std::size_t i = 0; i < sizes.size(); ++i)
                    EXPECT_EQ(data.results.at(i).event->attachment.size, sizes[i]);
                EXPECT_EQ(data.bytes, 5 * (sizeof(RetrievedEvent) + 16));
            }
            const Binary bytes{std::byte{0}, std::byte{1}, std::byte{255}};
            const auto binary = program(op(logical_and,
                op(equal, field_of(op(first, small), Field::blob), Value{bytes}),
                op(equal, op(length, first_blob), Value{4194304}),
                op(equal, first_blob, Field::blob)));
            EXPECT_EQ(ids(pull(db, binary, InitialRequest{10})), Ids{5});
            EXPECT_EQ(db.read_attachment({2, 0, 3}).data, bytes);
            EXPECT_EQ(db.read_attachment({5, 4194302, 5}).data, Binary(2));
            idle(db);
        }

        TEST_F(WeaveQLExecution, W31_D_UnusedAndDeliveredText)
        {
            append(1, 12, 4);
            append(2);
            write("UPDATE events SET message=printf('%.*c',131072,'x')||char(0)||'tail', "
                  "tag=printf('%.*c',131072,'t'), format=printf('%.*c',131072,'f'), "
                  "hostname=printf('%.*c',131072,'h'), process=printf('%.*c',131072,'p') WHERE ingestion_id=1");
            auto db = reader({1, 1024});
            const auto begin = op(first, subquery({.limit = 1}));
            {
                const MetadataLimit limit(db);
                const auto input = program(op(logical_and, op(equal, Field::counter, Value{2}),
                    op(equal, field_of(begin, Field::pid), Value{23}),
                    op(equal, field_of(begin, Field::severity), NamedConstant{"error"})));
                EXPECT_EQ(ids(pull(db, input, InitialRequest{10})), Ids{2});
            }
            const auto text = std::string(131072, 'x') + std::string("\0tail", 5);
            const auto input = program(op(equal, field_of(begin, Field::message), Value{text}));
            const auto part = pull(db, input, InitialRequest{10});
            EXPECT_EQ(ids(part), Ids{1});
            const auto data = db.get_events(ids(part));
            EXPECT_GT(data.bytes, 1024u);
            EXPECT_EQ(data.results.at(0).event->message, text);
            EXPECT_EQ(data.results.at(0).event->tag, std::string(131072, 't'));
            EXPECT_EQ(data.results.at(0).event->attachment.format, std::string(131072, 'f'));
            EXPECT_EQ(ids(pull(db, input, part.next.value())), Ids{2});
        }

        TEST_F(WeaveQLExecution, W31_E_HistorySearchAndIntervals)
        {
            append(1, 12 * hour);
            append(2, 11 * hour);
            write("UPDATE events SET blob=zeroblob(1048576)");
            auto db = reader({1});
            const auto earlier = subquery({.predicate = op(equal, Field::time, Variable{"NOW"})});
            const auto key = field_of(op(first, earlier), Field::pid);
            const auto filter = op(equal, Field::pid, key);
            const auto search = SemanticAnalyzer::analyze_search(
                {.query = {op(logical_and, since(), filter)}},
                op(equal, Field::counter, field_of(op(last, subquery({})), Field::counter)));
            const auto& input = search.program();
            const MetadataLimit limit(db);
            const auto start = pull(db, input, InitialRequest{3});
            EXPECT_EQ(ids(start), Ids{1});
            const auto origin = start.start.origin;
            append(3);
            append(4);
            time = {15 * hour};
            EXPECT_EQ(ids(pull(db, input, start.next.value())), Ids{2});
            EXPECT_EQ(ids(pull(db, search, HistoryRequest{origin, 1, 1})), Ids{2});
            auto part = pull(db, input, IncrementRequest{origin, 5, 2});
            EXPECT_EQ(ids(part), Ids{3});
            append(5);
            part = pull(db, input, part.next.value());
            EXPECT_EQ(ids(part), Ids{4});
            EXPECT_EQ(part.completed_through(), 4);
            write("DELETE FROM events WHERE ingestion_id=1");
            EXPECT_TRUE(pull(db, input, start.next.value()).entries.empty());
            EXPECT_TRUE(pull(db, program(op(logical_not, filter)), start.next.value()).entries.empty());
            EXPECT_EQ(ids(pull(db, program(op(is_null, filter)), start.next.value())), Ids{2});
            EXPECT_EQ(samples, 1);
        }

        constexpr auto day_ns = 24 * hour;
        constexpr auto minute_ns = hour / 60;
        constexpr auto minimum_ns = std::numeric_limits<std::int64_t>::min();

        // All expected instants in the fixtures are specified directly in UTC.
        std::int64_t utc(int y, unsigned m, unsigned d, int h = 0, int minute = 0)
        {
            using namespace std::chrono;
            return sys_days{year{y}/month{m}/day{d}}.time_since_epoch().count() * day_ns +
                   h * hour + minute * minute_ns;
        }

        AnalyzedProgram bounded(Expression predicate)
        {
            return SemanticAnalyzer::analyze({.query = {
                op(logical_and, op(greater_equal, Field::time, Value{Timestamp{minimum_ns}}), std::move(predicate))}});
        }

        class CalendarExecution : public WeaveQLExecution {
        protected:
            Ids select(Expression predicate, int minutes = 0)
            {
                auto db = reader();
                return ids(pull(db, bounded(std::move(predicate)), InitialRequest{100, Direction::ascending, minutes}));
            }
        };

        TEST_F(CalendarExecution, W33_C_ReusedLocalProgram)
        {
            const auto midnight = utc(2026, 7, 1);
            for (auto h : {9, 10, 12, 16})
                append(h, midnight + h * hour + 7);
            auto db = reader();
            const Date d{2026, 7, 1};
            const auto noon = TimeOfDay::hms(12, 0, 0, 7);
            const auto query = [&](std::optional<int> offset) {
                return SemanticAnalyzer::analyze({.query = {
                    op(equal, Field::time, Value{LocalDateTime{d, noon, offset}})}});
            };
            const auto local = query({});
            EXPECT_EQ(ids(pull(db, local, InitialRequest{4})), Ids{12});
            const auto positive = query(180);
            const auto negative = query(-240);
            for (int offset : {0, 120, -240}) {
                const InitialRequest start{4, Direction::ascending, offset};
                EXPECT_EQ(ids(pull(db, local, start)), Ids{offset == 0 ? 12 : offset == 120 ? 10 : 16});
                EXPECT_EQ(ids(pull(db, positive, start)), Ids{9});
                EXPECT_EQ(ids(pull(db, negative, start)), Ids{16});
            }
        }

        TEST_F(CalendarExecution, W32_C_DateOrderingAndChains)
        {
            const auto start = utc(2024, 2, 29);
            append(1, start - 1);
            append(2, start);
            append(3, start + 13 * hour);
            append(4, start + day_ns - 1);
            append(5, start + day_ns);
            const Value d{Date{2024, 2, 29}}, next{Date{2024, 3, 1}};
            const auto test = [&](Opcode code, Opcode reversed, const Ids& expected) {
                EXPECT_EQ(select(op(code, Field::time, d)), expected);
                EXPECT_EQ(select(op(reversed, d, Field::time)), expected);
            };
            test(equal, equal, {2,3,4});
            test(not_equal, not_equal, {1,5});
            test(less, greater, {1});
            test(less_equal, greater_equal, {1,2,3,4});
            test(greater, less, {5});
            test(greater_equal, less_equal, {2,3,4,5});
            const Ids leap{2,3,4};
            EXPECT_EQ(select(ComparisonChain{{d, Field::time, next}, {less_equal, less}}), leap);
            EXPECT_EQ(select(ComparisonChain{{d, Field::time, d}, {less_equal, less_equal}}), leap);
            EXPECT_EQ(select(op(equal, op(extract_date, Field::time), d)), leap);
            time = {start + 14 * hour};
            EXPECT_EQ(select(ComparisonChain{{d, Field::time, Variable{"NOW"}}, {less_equal, less}}), (Ids{2,3}));
            auto db = reader();
            const auto input = SemanticAnalyzer::analyze({.bindings = {{"day", d}, {"alias", Variable{"day"}}},
                .query = {op(equal, Field::time, Variable{"alias"})}});
            EXPECT_EQ(ids(pull(db, input, InitialRequest{10})), leap);
            append(6, -1);
            append(7, 0);
            EXPECT_EQ(select(op(equal, Field::time, Value{Date{1969, 12, 31}})), Ids{6});
            EXPECT_EQ(select(op(equal, Field::time, Value{Date{1970, 1, 1}})), Ids{7});
        }

        TEST_F(CalendarExecution, W32_D_RecurringWallTime)
        {
            std::int64_t id{};
            for (auto ns : std::array<std::int64_t, 11>{-1, 0, 30 * minute_ns - 1, 30 * minute_ns, 9 * hour,
                     14 * hour + 30 * minute_ns, 14 * hour + 30 * minute_ns + 1, 18 * hour, 23 * hour,
                     day_ns, day_ns + 14 * hour + 30 * minute_ns})
                append(++id, ns);
            const auto tod = [](unsigned h, unsigned m = 0) -> Value { return TimeOfDay::hms(h, m); };
            EXPECT_EQ(select(op(equal, Field::time, tod(14, 30))), (Ids{6,11}));
            EXPECT_EQ(select(op(equal, tod(0), Field::time)), (Ids{2,10}));
            EXPECT_EQ(select(op(equal, op(extract_tod, Field::time), Value{TimeOfDay{day_ns - 1}})), Ids{1});
            EXPECT_EQ(select(ComparisonChain{{tod(0), Field::time, tod(0, 30)}, {less_equal, less}}), (Ids{2,3,10}));
            const Ids working{5,6,7,11};
            EXPECT_EQ(select(ComparisonChain{{tod(9), Field::time, tod(18)}, {less_equal, less}}), working);
            EXPECT_EQ(select(ComparisonChain{{tod(18), Field::time, tod(9)}, {greater, greater_equal}}), working);
            EXPECT_EQ(select(op(logical_or, op(greater_equal, Field::time, tod(23)), op(less, Field::time, tod(6)))),
                      (Ids{1,2,3,4,9,10}));
            EXPECT_EQ(select(op(less, op(extract_tod, Field::time), op(extract_tod, Variable{"NOW"}))),
                      (Ids{2,3,4,5,10}));
        }

        TEST_F(CalendarExecution, W33_A_DefaultAndExplicitUTC)
        {
            append(1, -1);
            append(2, 0);
            append(3, day_ns);
            auto db = reader();
            const auto input = SemanticAnalyzer::analyze({.query = {op(equal, Field::time, Value{Date{1970,1,1}})}});
            const auto implicit = pull(db, input, InitialRequest{5});
            const auto zero = pull(db, input, InitialRequest{5, Direction::ascending, 0});
            EXPECT_EQ(ids(implicit), Ids{2});
            EXPECT_EQ(implicit.entries, zero.entries);
            EXPECT_EQ(implicit.start.origin.clock.utc_offset_minutes, 0);
            EXPECT_EQ(zero.start.origin.clock.utc_offset_minutes, 0);
        }

        TEST_F(CalendarExecution, W33_B_FractionalHourOffsets)
        {
            const auto base = utc(2026,12,1);
            append(1, base - 345 * minute_ns);
            append(2, base - 330 * minute_ns);
            append(3, base + 300 * minute_ns);
            append(4, base + 1439 * minute_ns);
            append(5, base - 1439 * minute_ns);
            std::int64_t id{};
            for (int offset : {345, 330, -300, -1439, 1439}) {
                const Ids expected{++id};
                EXPECT_EQ(select(op(equal, Field::time, Value{TimeOfDay{}}), offset), expected);
                EXPECT_EQ(select(op(equal, Field::time, Value{LocalDateTime{{2026,12,1}, {}}}), offset), expected);
            }
        }

        TEST_F(CalendarExecution, W33_C_ExplicitOffsetAndProjection)
        {
            const Date day{2026,12,1};
            const auto t = TimeOfDay::hms(14,30,0,123);
            append(1, utc(2026,12,1,12,30) + 123);
            append(2, utc(2026,12,1,13,30) + 123);
            append(3, utc(2026,12,1,14,30) + 123);
            const Value absolute{LocalDateTime{day,t,120}};
            EXPECT_EQ(select(op(equal, Field::time, Value{LocalDateTime{day,t}}), 60), Ids{2});
            EXPECT_EQ(select(op(equal, Field::time, Value{LocalDateTime{day,t,0}}), 60), Ids{3});
            EXPECT_EQ(select(op(equal, Field::time, absolute), 60), Ids{1});
            EXPECT_EQ(select(op(logical_and, op(equal, Field::time, absolute),
                op(equal, op(extract_tod, absolute), Value{TimeOfDay::hms(13,30,0,123)})), 60), Ids{1});
            const Value next{LocalDateTime{{2026,12,2}, {}, 120}};
            EXPECT_EQ(select(op(equal, Field::time, op(extract_date, next)), 60), (Ids{1,2,3}));
        }

        TEST_F(CalendarExecution, W33_D_CrossDateBoundaries)
        {
            const auto start = utc(2026,12,31,19);
            append(1, start - 1);
            append(2, start);
            append(3, start + day_ns - 1);
            append(4, start + day_ns);
            const Value d{Date{2027,1,1}};
            EXPECT_EQ(select(op(equal, d, Field::time), 300), (Ids{2,3}));
            EXPECT_EQ(select(op(equal, d, Field::time), -300), (Ids{3,4}));
            EXPECT_EQ(select(op(greater, d, Field::time), 300), Ids{1});
            EXPECT_EQ(select(op(greater, Field::time, d), 300), Ids{4});
            EXPECT_EQ(select(op(less_equal, Field::time, d), 300), (Ids{1,2,3}));
            const auto input = SemanticAnalyzer::analyze({.query = {op(logical_and, op(equal, Field::time, d),
                op(equal, op(count, subquery({})), Value{2}))}});
            auto db = reader();
            EXPECT_EQ(ids(pull(db, input, InitialRequest{10, Direction::ascending, 300})), (Ids{2,3}));
        }

        TEST_F(CalendarExecution, W33_E_RecurringLocalIntervals)
        {
            for (int i = 0; i < 2; ++i) {
                const auto start = utc(2026,2,28,18,15) + i * day_ns;
                append(4*i + 1, start - 1);
                append(4*i + 2, start);
                append(4*i + 3, start + 30 * minute_ns - 1);
                append(4*i + 4, start + 30 * minute_ns);
            }
            const Value from{TimeOfDay{}}, until{TimeOfDay::hms(0,30)};
            const Ids expected{2,3,6,7};
            EXPECT_EQ(select(ComparisonChain{{from, Field::time, until}, {less_equal, less}}, 345), expected);
            EXPECT_EQ(select(ComparisonChain{{until, Field::time, from}, {greater, greater_equal}}, 345), expected);
            EXPECT_EQ(select(op(logical_or, op(greater_equal, Field::time, Value{TimeOfDay::hms(23,0)}),
                                op(less, Field::time, until)), 345), (Ids{1,2,3,5,6,7}));
        }

        TEST_F(CalendarExecution, W33_F_OneOffsetThroughoutHistory)
        {
            std::int64_t id{};
            for (const unsigned month : {1u,3u,6u,7u,10u,12u}) {
                const unsigned day = month == 3 ? 29 : month == 10 ? 25 : 1;
                const auto start = utc(2026,month,day,0,30);
                append(++id, start);
                append(++id, start + hour);
                append(++id, utc(2026,month,day,11));
                time = {start + day_ns};
                EXPECT_EQ(select(op(equal, Field::time, op(subtract, Variable{"NOW"}, Value{Duration{day_ns}})),
                                 60), Ids{id - 2});
                const Value literal{LocalDateTime{{2026,month,day}, TimeOfDay::hms(2,30)}};
                EXPECT_EQ(select(op(equal, Field::time, literal), 60), Ids{id - 1});
            }
            EXPECT_EQ(select(op(equal, Field::time, Value{TimeOfDay::hms(12,0)}), 60), (Ids{3,6,9,12,15,18}));
            EXPECT_EQ(select(op(equal, Field::time, Value{TimeOfDay::hms(2,30)}), 60), (Ids{2,5,8,11,14,17}));
            EXPECT_EQ(select(op(equal, Field::time, Value{TimeOfDay::hms(2,30)}), 120), (Ids{1,4,7,10,13,16}));
        }

        TEST_F(CalendarExecution, W33_G_ExtremeProjections)
        {
            append(1, minimum_ns);
            append(2, minimum_ns + 1);
            append(3, -1);
            append(4, high - 1);
            append(5, high);
            const auto endpoint = [&](int offset, Date day, std::int64_t tod, std::int64_t id, int step) {
                EXPECT_EQ(select(op(equal, Field::time, Value{day}), offset), id == 1 ? (Ids{1,2}) : (Ids{4,5}));
                for (auto delta : {0, step}) {
                    const Value wall{LocalDateTime{day, TimeOfDay{tod + delta}}};
                    EXPECT_EQ(select(op(equal, Field::time, wall), offset), Ids{id + delta});
                    EXPECT_EQ(select(op(equal, op(extract_tod, Field::time), Value{TimeOfDay{tod + delta}}),
                                     offset), Ids{id + delta});
                    EXPECT_EQ(select(op(equal, op(extract_date, wall), Value{day}), offset), (Ids{1,2,3,4,5}));
                }
            };
            endpoint(-1439, {1677,9,20}, 823145224192LL, 1, 1);
            endpoint(1439, {1677,9,22}, 703145224192LL, 1, 1);
            endpoint(-1439, {2262,4,10}, 85696854775807LL, 5, -1);
            endpoint(1439, {2262,4,12}, 85576854775807LL, 5, -1);
            const Value before{Date{1600,1,1}}, after{Date{2400,1,1}};
            EXPECT_TRUE(select(op(equal, Field::time, before), -1439).empty());
            EXPECT_TRUE(select(op(greater_equal, Field::time, after), 1439).empty());
            EXPECT_EQ(select(ComparisonChain{{before, Field::time, after}, {less, less}}, 1439), (Ids{1,2,3,4,5}));
            EXPECT_EQ(select(op(equal, Field::time, Value{TimeOfDay{day_ns - minute_ns - 1}}), -1), Ids{3});
        }

        TEST_F(CalendarExecution, W32_F_SignedLimits)
        {
            append(1, minimum_ns);
            append(2, -1);
            append(3, 0);
            append(4, high);
            const LocalDateTime lo{{1677, 9, 21}, TimeOfDay::hms(0, 12, 43, 145224192)};
            const LocalDateTime hi{{2262, 4, 11}, TimeOfDay::hms(23, 47, 16, 854775807)};
            for (const auto& v : {lo, hi}) {
                const Ids expected{v == lo ? 1 : 4};
                EXPECT_EQ(select(op(equal, Field::time, Value{v})), expected);
                EXPECT_EQ(select(op(equal, Field::time, Value{v.date})), expected);
                EXPECT_EQ(select(op(equal, Field::time, Value{v.time})), expected);
            }
            EXPECT_EQ(select(op(equal, Field::time, Value{Date{2262,4,12}}), 330), Ids{4});
            EXPECT_EQ(select(op(equal, Field::time, Value{TimeOfDay::hms(5,17,16,854775807)}), 330), Ids{4});
            EXPECT_EQ(select(op(equal, Field::time, Value{Date{1677,9,20}}), -300), Ids{1});
            EXPECT_TRUE(select(op(less, Field::time, Value{lo.date})).empty());
            EXPECT_TRUE(select(op(greater, Field::time, Value{hi.date})).empty());
            const Value ns{Duration{1}};
            EXPECT_EQ(select(op(is_null, op(add, Field::time, ns))), Ids{4});
            EXPECT_EQ(select(op(is_null, op(subtract, Field::time, ns))), Ids{1});
            EXPECT_EQ(select(op(equal, op(add, ns, Field::time), Value{Timestamp{0}})), Ids{2});
            time = {604'800'000'000'000LL};
            const auto week = op(multiply, Value{Duration{day_ns}}, Value{7});
            EXPECT_EQ(select(op(equal, op(subtract, Variable{"NOW"}, Field::time), week), 120), Ids{3});
        }

        TEST_F(CalendarExecution, W32_G_AlignedCollections)
        {
            append(1, -1);
            append(2, 0);
            append(3, hour);
            append(4, day_ns);
            const Value d{Date{1970,1,1}}, midnight{TimeOfDay{}};
            for (const auto& v : {d, midnight}) {
                const auto expected = select(op(equal, Field::time, v));
                EXPECT_EQ(select(op(in, Field::time, op(list, v))), expected);
                EXPECT_EQ(select(op(in, v, op(list, Field::time))), expected);
                EXPECT_EQ(select(op(not_in, Field::time, op(list, v))), select(op(not_equal, Field::time, v)));
            }
            const auto events = subquery({.order_by = {{Field::time}}});
            const auto stamps = field_of(events, Field::time);
            const auto dates = op(extract_date, stamps);
            const auto times = op(extract_tod, stamps);
            const auto pair = op(tuple, dates, times);
            const auto match = [&](const Value& a, const Value& b) {
                return select(op(in, op(tuple, a, b), pair));
            };
            const Ids all_ids{1,2,3,4};
            EXPECT_EQ(match(d, Value{TimeOfDay{hour}}), all_ids);
            EXPECT_TRUE(match(Value{Date{1970,1,2}}, Value{TimeOfDay{hour}}).empty());
            EXPECT_EQ(select(op(equal, Field::time, op(min, dates))), Ids{1});
            EXPECT_EQ(select(op(equal, Field::time, op(max, dates))), Ids{4});
            EXPECT_EQ(select(op(equal, Field::time, op(min, times))), (Ids{2,4}));
            EXPECT_EQ(select(op(equal, Field::time, op(max, times))), Ids{1});
            const auto endpoint = [&](Opcode which, const Expression& q) {
                return op(extract_date, field_of(op(which, q), Field::time));
            };
            EXPECT_EQ(select(op(equal, Field::time, endpoint(first, events))), Ids{1});
            EXPECT_EQ(select(op(equal, Field::time, endpoint(last, events))), Ids{4});
            EXPECT_EQ(select(op(is_null, endpoint(single, events))), all_ids);
            const auto one = subquery({.predicate = op(equal, Field::counter, Value{2})});
            EXPECT_EQ(select(op(equal, Field::time, endpoint(single, one))), (Ids{2,3}));

            const auto narrow = subquery({.predicate = op(equal, Field::time, midnight)});
            const auto input = SemanticAnalyzer::analyze({
                .bindings = {{"dates", dates}, {"copy", Variable{"dates"}}},
                .query = {op(logical_and, op(equal, Field::time, d),
                    op(equal, op(count, Variable{"dates"}), Value{2}),
                    op(equal, op(max, Variable{"copy"}), d),
                    op(equal, op(count, narrow), Value{1}))}});
            auto db = reader();
            EXPECT_EQ(ids(pull(db, input, InitialRequest{5})), (Ids{2,3}));
        }

        TEST_F(CalendarExecution, W33_H_ClockAndOffsetContinuations)
        {
            const auto base = utc(2026, 7, 1, 22, 15);
            time = {base + hour};
            const auto search = SemanticAnalyzer::analyze_search(
                {.query = {op(logical_and, op(equal, Field::time, Value{Date{2026,7,2}}),
                             op(less, Field::time, Variable{"NOW"}))}},
                op(less, Field::time, Value{TimeOfDay::hms(0,30)}));
            const auto& input = search.program();
            append(1, base);
            append(2, base + 30 * minute_ns);
            append(3, base + 1);
            append(4, base + hour);
            auto db = reader({1});
            const auto head = pull(db, input, InitialRequest{2, Direction::ascending, 120});
            const auto origin = head.start.origin;
            EXPECT_EQ(ids(head), Ids{1});
            EXPECT_EQ(head.status, more_in_page);
            time = {base + day_ns};
            const auto check = [&](const QueryChunk& part, std::int64_t id) {
                EXPECT_EQ(ids(part), Ids{id});
                EXPECT_EQ(part.start.origin.clock.utc_offset_minutes, 120);
                EXPECT_EQ(part.start.origin.clock.now, Timestamp{base + hour});
            };
            auto chunk = pull(db, input, head.next.value());
            check(chunk, 2);
            EXPECT_EQ(chunk.status, more_pages);
            check(pull(db, input, chunk.next.value()), 3);
            check(pull(db, input, head.next.value()), 2);
            check(pull(db, search, HistoryRequest{origin, 1, 1}), 3);
            check(pull(db, search, HistoryRequest{origin, 1, 3, desc}), 1);
            append(5, base);
            append(6, base + 1);
            chunk = pull(db, input, IncrementRequest{origin, 2, 4});
            check(chunk, 5);
            append(7, base);
            const auto rest = pull(db, input, chunk.next.value());
            check(rest, 6);
            EXPECT_EQ(rest.completed_through(), 6);
            check(pull(db, input, IncrementRequest{origin, 2, 6}), 7);
            EXPECT_EQ(samples, 1);
            const auto independent = pull(db, input, InitialRequest{10, Direction::ascending, -300});
            EXPECT_TRUE(independent.entries.empty());
            EXPECT_EQ(independent.start.origin.clock.utc_offset_minutes, -300);
            EXPECT_EQ(independent.start.origin.clock.now, time);
            check(pull(db, input, chunk.next.value()), 6);
            EXPECT_EQ(db.read_attachment({2, 1, 1}).data, Binary{std::byte{1}});
            write("DELETE FROM events WHERE ingestion_id=2");
            check(pull(db, input, head.next.value()), 3);
            expect_error(Error::not_found, [&] { (void)db.read_attachment({2, 0, 1}); });
            idle(db);
        }

        TEST_F(CalendarExecution, W33_G_DiagnosticsAndRecovery)
        {
            using Code = GenerationErrorCode;
            append(1, 0);
            auto db = reader();
            const auto reject = [&](Code expected, LocalDateTime literal, int minutes = 60) {
                const auto input = SemanticAnalyzer::analyze({.query = {op(equal, Field::time, Value{literal})}});
                try {
                    (void)db.execute(input, InitialRequest{1, Direction::ascending, minutes});
                    FAIL() << "Expected a temporal diagnostic";
                } catch (const ExecutionError& e) {
                    EXPECT_EQ(e.code, Error::generation);
                    EXPECT_EQ(e.generation_code, expected) << e.what();
                }
                idle(db);
                EXPECT_EQ(ids(pull(db, all, InitialRequest{1})), Ids{1});
            };
            const auto t = TimeOfDay::hms(2,30);
            for (int offset : {-1440, 1440, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()})
                reject(Code::invalid_offset, {{2026,1,1}, t, 0}, offset);
            const auto folded = program(op(is_not_null, Value{LocalDateTime{{2400,1,1}, t}}));
            expect_error(Error::generation, [&] {
                (void)db.execute(folded, InitialRequest{1, Direction::ascending, 120});
            });
            idle(db);
            reject(Code::timestamp_out_of_range, {{32767,12,31}, t});
            reject(Code::timestamp_out_of_range, {{1677,9,21}, TimeOfDay::hms(0,12,43,145224191), 0});
            reject(Code::timestamp_out_of_range, {{2262,4,11}, TimeOfDay::hms(23,47,16,854775808)}, 0);
        }

        TEST_F(WeaveQLExecution, W4_E_ImmutableParameters)
        {
            using enum ScalarType;
            using Code = SemanticErrorCode;
            const Program input{.query = {op(logical_and,
                op(greater_equal, NamedField{"TiMe"}, op(subtract, Variable{"nOw"}, Variable{"period"})),
                op(equal, Field::hostname, Variable{"host"}),
                op(greater_equal, Field::severity, NamedConstant{"InFO"}),
                op(is_null, Variable{"optional"}),
                op(in, op(tuple, Field::counter, Field::pid), Variable{"keys"}))}};
            const ParameterDeclarations declarations{{"Period",{duration}}, {"HOST",{text}},
                {"optional",{integer,true}}, {"keys",list_of({TupleType{{{integer},{integer}}}})}};
            const auto plan = SemanticAnalyzer::analyze(input, declarations);
            ParameterValues data{{"period",Value{Duration{day_ns}}}, {"Host",Value{"host"}}, {"optional",Value{nullptr}},
                {"keys",op(list, op(tuple,Value{1},Value{23}), op(tuple,Value{2},Value{23}))}};
            const auto values = bind_parameters(plan, data);
            EXPECT_EQ(values->at(2).type, (ResultType{integer,true}));
            append(1);
            append(2);
            auto db = reader({1});
            auto chunk = pull(db, plan, InitialRequest{2, Direction::ascending, 60, values});
            EXPECT_EQ(ids(chunk), Ids{1});
            data[1].expression = Value{"host' OR 1=1 --"};
            EXPECT_TRUE(pull(db, plan, InitialRequest{2, Direction::ascending, 60, bind_parameters(plan,data)}).entries.empty());
            EXPECT_EQ(ids(pull(db, plan, chunk.next.value())), Ids{2});
            EXPECT_EQ(chunk.next->origin.parameters, values);
            expect_error(Error::generation, [&] { (void)db.execute(plan, InitialRequest{2}); });
            idle(db);
            const auto reject = [&](Code expected, auto action) {
                try {
                    action();
                    FAIL() << "Expected parameter error";
                } catch (const SemanticError& e) {
                    EXPECT_EQ(e.code, expected) << e.what();
                }
            };
            reject(Code::reserved_binding, [&] { (void)SemanticAnalyzer::analyze(input, {{"now",{text}}}); });
            reject(Code::duplicate_parameter, [&] { (void)SemanticAnalyzer::analyze(input, {{"a",{text}},{"A",{text}}}); });
            reject(Code::parameter_conflict, [&] {
                (void)SemanticAnalyzer::analyze({.bindings={{"a",Value{0}}},.query={since()}}, {{"A",{text}}});
            });
            reject(Code::missing_parameter, [&] { (void)bind_parameters(plan, {}); });
            data.push_back({"extra",Value{1}});
            reject(Code::unexpected_parameter, [&] { (void)bind_parameters(plan, data); });
            data.back().name = "HOST";
            reject(Code::duplicate_parameter, [&] { (void)bind_parameters(plan, data); });
            data.pop_back();
            data[1].expression = Value{nullptr};
            reject(Code::invalid_null, [&] { (void)bind_parameters(plan, data); });
            data[1].expression = Field::hostname;
            reject(Code::parameter_type, [&] { (void)bind_parameters(plan, data); });
        }

        TEST_F(WeaveQLExecution, W4_I_TextEntryPoints)
        {
            append(1);
            auto db = reader();
            EXPECT_EQ(ids(execute_text(db, "time >= $now - 1d AND pid = $p", {4},
                                       {{"p",{ScalarType::integer}}}, {{"P",Value{23}}})), Ids{1});
            const auto search = analyze_navigation("time >= $now - 1d", "pid = 23");
            EXPECT_EQ(ids(pull(db, search, InitialRequest{4})), Ids{1});
            try {
                (void)execute_text(db, "time >= $now AND pid IN FIRST([{}.pid])", {4});
                FAIL();
            } catch (const ExecutionError& e) {
                EXPECT_GT(e.span.begin, 0u);
                EXPECT_EQ(e.span.line, 1u);
            }
        }

        TEST_F(CalendarExecution, OFFSET_E_F_I_AbsoluteAndSourceCalendars)
        {
            const auto instant = utc(2026,12,31,23,30) + 987654321;
            time = {instant};
            for (int i = 1; i <= 5; ++i)
                append(i, instant);
            write("UPDATE events SET utc_offset_minutes = CASE counter WHEN 1 THEN 120 WHEN 2 THEN -300 "
                  "WHEN 3 THEN 0 WHEN 4 THEN 345 END");
            auto db = reader();
            auto match = [&](std::string fragment, int offset = 60) {
                return ids(execute_text(db, "time >= $now - 1d AND " + fragment,
                                        {20, Direction::ascending, offset}));
            };
            const Ids all_ids{1,2,3,4,5};
            for (int minutes : {60,-120}) {
                EXPECT_EQ(match("time = $now", minutes), all_ids);
                EXPECT_EQ(match("local_time = time AND local_time - time = 0ns", minutes), (Ids{1,2,3,4}));
                EXPECT_EQ(match("local_time.date = @2027-01-01", minutes), (Ids{1,4}));
                EXPECT_EQ(match("@2026-12-31 = local_time", minutes), (Ids{2,3}));
                EXPECT_EQ(match("@2026-12-31 <= local_time < @2027-01-01", minutes), (Ids{2,3}));
                EXPECT_EQ(match("local_time.tod = @05:15:00.987654321", minutes), Ids{4});
                EXPECT_EQ(match("@01:30 <= local_time < @02:00", minutes), Ids{1});
                EXPECT_EQ(match("@06:00 > local_time >= @00:00", minutes), (Ids{1,4}));
                EXPECT_EQ(match("local_time IN [@01:30:00.987654321]", minutes), Ids{1});
                EXPECT_EQ(match("(local_time + 1h).date = @2027-01-01", minutes), (Ids{1,3,4}));
                EXPECT_EQ(match("utc_offset = 120", minutes), Ids{1});
                EXPECT_EQ(match("utc_offset IS NULL AND local_time IS NULL AND local_time.date IS NULL", minutes), Ids{5});
                EXPECT_EQ(match("utc_offset = 0", minutes), Ids{3});
                EXPECT_EQ(match("time.date = @2027-01-01", minutes), minutes == 60 ? all_ids : Ids{});
                EXPECT_EQ(match("time.tod = @21:30:00.987654321", minutes), minutes == 60 ? Ids{} : all_ids);
            }
            EXPECT_THROW((void)analyze_text("local_time.date = @2027-01-01"), SemanticError);
            EXPECT_THROW((void)analyze_text("local_time >= $now - 1d"), SemanticError);
            EXPECT_THROW((void)analyze_text("time >= local_time"), SemanticError);
            const auto data = db.get_events(Ids{1,2,3,5});
            ASSERT_EQ(data.results.size(), 4u);
            EXPECT_EQ(data.results[0].event->utc_offset_minutes, 120);
            EXPECT_EQ(data.results[1].event->utc_offset_minutes, -300);
            EXPECT_EQ(data.results[2].event->utc_offset_minutes, 0);
            EXPECT_FALSE(data.results[3].event->utc_offset_minutes);
            EXPECT_EQ(data.results[3].event->time, Timestamp{instant});
        }

        TEST_F(CalendarExecution, OFFSET_E_G_LeapDayAndRepeatedHour)
        {
            append(1, utc(2024,3,1) - 1);
            append(2, utc(2024,2,29,23,30));
            append(3, utc(2026,11,1,5,30));
            append(4, utc(2026,11,1,6,30));
            write("UPDATE events SET utc_offset_minutes=CASE counter WHEN 1 THEN 0 WHEN 2 THEN 30 "
                  "WHEN 3 THEN -240 ELSE -300 END");
            auto db = reader();
            auto match = [&](std::string fragment) {
                return ids(execute_text(db, "time >= @2024-01-01 AND " + fragment, {10}));
            };
            EXPECT_EQ(match("local_time = @2024-02-29 AND local_time.tod = @23:59:59.999999999"), Ids{1});
            EXPECT_EQ(match("local_time.date = @2024-03-01 AND local_time = @00:00"), Ids{2});
            EXPECT_EQ(match("local_time.tod = @01:30"), (Ids{3,4}));
            EXPECT_EQ(match("time = @05:30"), Ids{3});
            EXPECT_EQ(match("time = @06:30"), Ids{4});
            EXPECT_EQ(match("local_time - FIRST({counter = 3}).local_time = 1h"), Ids{4});
        }

        TEST_F(CalendarExecution, OFFSET_H_NestedSourceContexts)
        {
            time = {utc(2026,12,1,23,30)};
            for (int i = 1; i <= 3; ++i)
                append(i, utc(2026,12,1,23,30));
            write("UPDATE events SET utc_offset_minutes = CASE counter WHEN 1 THEN 120 WHEN 2 THEN -300 END");
            auto db = reader();
            auto match = [&](std::string fragment) {
                return ids(execute_text(db, "LET $e = {utc_offset IS NOT NULL ORDER BY counter}; "
                                        "time >= $now - 7d AND " + fragment, {10,Direction::ascending,-420}));
            };
            const Ids both{1,2,3};
            EXPECT_EQ(match("FIRST($e).local_time.date = @2026-12-02"), both);
            EXPECT_EQ(match("LAST($e.local_time).date = @2026-12-01"), both);
            EXPECT_EQ(match("FIRST($e.local_time) = @01:30"), both);
            EXPECT_EQ(match("FIRST($e.local_time.date) = @2026-12-02"), both);
            EXPECT_EQ(match("LAST($e).local_time.tod = @18:30"), both);
            EXPECT_EQ(match("SINGLE({counter=1}.local_time).tod = @01:30"), both);
            EXPECT_EQ(match("FIRST([local_time, time]).date = @2026-12-02"), Ids{1});
            EXPECT_EQ(match("MIN([local_time]).date = @2026-12-02"), Ids{1});
            EXPECT_EQ(match("@01:30 IN $e.local_time"), both);
            EXPECT_EQ(match("(counter, local_time) IN $e.(counter, local_time)"), (Ids{1,2}));
            EXPECT_EQ(match("counter IN {local_time.date = @2026-12-02}.counter"), Ids{1});
            EXPECT_EQ(match("@01:00 <= FIRST($e).local_time < @02:00"), both);
            EXPECT_EQ(ids(execute_text(db, "LET $stamp = FIRST({}).local_time; "
                                        "time >= $now - 1d AND $stamp.tod = @01:30", {10})), both);
        }

        TEST_F(CalendarExecution, W4_J_OFFSET_H_StableTextRequests)
        {
            const auto base = utc(2026,12,1,23,15);
            time = {base + hour};
            using enum ScalarType;
            const auto search = analyze_navigation(
                "time >= $NOW - $period AND time < $NOW AND hostname = $host AND time.date = @2026-12-02",
                "local_time < @02:00 AND utc_offset = $zone",
                {{"period",{duration}}, {"host",{text}}, {"zone",{integer}}});
            const auto& plan = search.program();
            ParameterValues inputs{{"period",Value{Duration{hour}}},{"host",Value{"host"}},{"zone",Value{120}}};
            const auto add_event = [&](int id) {
                append(id, base + id);
                write("UPDATE events SET utc_offset_minutes=CASE WHEN counter=2 THEN 0 ELSE 120 END");
            };
            for (int i = 1; i <= 4; ++i)
                add_event(i);
            write("UPDATE events SET message=printf('%04096d',1) WHERE counter=1");
            auto db = reader({1,512,2});
            const auto head = pull(db, plan, InitialRequest{2,Direction::ascending,60,bind_parameters(plan,inputs)});
            const auto origin = head.start.origin;
            ASSERT_EQ(ids(head), Ids{1});
            const auto first_data = db.get_events(ids(head));
            EXPECT_GT(first_data.bytes, 512u);
            EXPECT_EQ(first_data.results[0].event->utc_offset_minutes, 120);
            EXPECT_EQ(first_data.results[0].event->attachment.size, 3u);
            EXPECT_EQ(first_data.results[0].event->ingestion_id, 1);
            EXPECT_EQ(db.read_attachment({1,0,3}).data, (Binary{std::byte{0}, std::byte{1}}));
            EXPECT_EQ(head.status, more_in_page);
            inputs.clear();
            time = {base + 3 * day_ns};
            const auto second = pull(db, plan, head.next.value());
            EXPECT_EQ(ids(second), Ids{2});
            EXPECT_EQ(second.status, more_pages);
            EXPECT_EQ(ids(pull(db, plan, head.next.value())), Ids{2});
            EXPECT_EQ(ids(pull(db, plan, second.next.value())), Ids{3});
            EXPECT_EQ(ids(pull(db, search, HistoryRequest{origin,1,1})), Ids{3});
            EXPECT_EQ(ids(pull(db, search, HistoryRequest{origin,1,3,desc})), Ids{1});
            write("DELETE FROM events WHERE ingestion_id=3");
            EXPECT_EQ(ids(pull(db, plan, second.next.value())), Ids{4});
            add_event(5);
            add_event(6);
            const auto next = pull(db, search, IncrementRequest{origin,2,4});
            EXPECT_EQ(ids(next), Ids{5});
            EXPECT_FALSE(next.completed_through());
            add_event(7);
            const auto tail = pull(db, search, next.next.value());
            EXPECT_EQ(ids(tail), Ids{6});
            EXPECT_EQ(tail.completed_through(), 6);
            EXPECT_EQ(tail.start.origin.clock.utc_offset_minutes, 60);
            EXPECT_EQ(tail.start.origin.clock.now, Timestamp{base+hour});
            EXPECT_EQ(tail.start.origin.parameters, origin.parameters);
            EXPECT_EQ(ids(pull(db, search, IncrementRequest{origin,2,6})), Ids{7});
            EXPECT_TRUE(pull(db, search, IncrementRequest{origin,2,7}).entries.empty());
            EXPECT_EQ(samples, 1);
        }

        TEST_F(CalendarExecution, W4_J_AllTutorialPrograms)
        {
            time = {utc(2026,12,1,10)};
            append(1, utc(2026,12,1,9), 4);
            append(2, utc(2026,12,1,9,30), 2);
            append(3, utc(2026,12,1,10), 6);
            append(4, utc(2026,11,30,23,30), 3);
            append(5, utc(2026,12,1,0,15)+1, 1);
            write(R"(UPDATE events SET
                hostname=CASE counter WHEN 5 THEN 'server03' WHEN 1 THEN 'server01' WHEN 3 THEN 'server01' ELSE 'server02' END,
                pid=CASE counter WHEN 5 THEN 25 WHEN 1 THEN 23 WHEN 3 THEN 23 ELSE 24 END,
                process=CASE counter WHEN 4 THEN 'Collector' ELSE 'app' END,
                message=CASE counter WHEN 1 THEN 'Timeout connecting' WHEN 2 THEN 'Retry'
                         WHEN 3 THEN 'Disk failure' WHEN 4 THEN 'OK' ELSE 'ok' END,
                utc_offset_minutes=CASE counter WHEN 1 THEN 120 WHEN 2 THEN -300 WHEN 3 THEN 0 WHEN 4 THEN 120 END)");
            auto db = reader();
            const std::vector<Ids> expected{
                {1,3}, // 1
                {1,2,3}, // 2
                {1,3}, // 3
                {1}, // 4
                {1,3}, // 5
                {5}, // 6
                {1,3}, // 7
                {1,3}, // 8
                {1,2,3,4}, // 9
                {1,4}, // 10
                {5}, // 11
                {3}, // 12
                {1,2,3,4}, // 13
                {1,2}, // 14
                {5}, // 15
                {2,4}, // 16
                {}, // 17
                {2}, // 18
                {1,2,3}, // 19
                {3}, // 20
                {3,4}, // 21
                {1,3,5}, // 22
                {2,4}, // 23
                {1,2,3,4,5}, // 24
                {1,2,3,4,5}, // 25
                {1,2,3,4,5}, // 26
                {1,3}, // 27
                {4}, // 28
                {5}, // 29
                {3}, // 30
                {1,2,3,4,5}, // 31
                {1,2,3,4,5}, // 32
                {3}, // 33
                {1,3}, // 34
                {2,3}, // 35
                {1,2,3,4,5}, // 36
                {1,2,3,4}, // 37
                {3}, // 38
            };
            std::ifstream file_in(fs::path(__FILE__).parent_path().parent_path().parent_path() /
                                  "docs" / "weaveql-examples.md");
            ASSERT_TRUE(file_in);
            std::size_t number{};
            for (std::string line; std::getline(file_in,line);) {
                if (line != "```weaveql")
                    continue;
                std::string query;
                while (std::getline(file_in,line) && line != "```")
                    query += line + "\n";
                ASSERT_EQ(line, "```");
                ASSERT_LT(number, expected.size());
                SCOPED_TRACE(query);
                ParameterDeclarations types;
                ParameterValues values;
                if (number == 4) {
                    types = {{"period",{ScalarType::duration}},{"host",{ScalarType::text}},{"level",{ScalarType::severity}}};
                    values = {{"period",Value{Duration{day_ns}}},{"host",Value{"server01"}},{"level",Value{Severity::error}}};
                }
                const auto result = execute_text(db, query, {20}, types, values);
                EXPECT_EQ(ids(result), expected[number]);
                EXPECT_EQ(result.status, exhausted);
                if (number == 0) {
                    const auto plan = SemanticAnalyzer::analyze({.query = {op(logical_and,
                        op(greater_equal, Field::time, op(subtract, Variable{"NOW"}, Value{Duration{hour}})),
                        op(greater_equal, Field::severity, Value{Severity::error}))}});
                    EXPECT_EQ(pull(db,plan,InitialRequest{20}).entries, result.entries);
                }
                ++number;
            }
            EXPECT_EQ(number, expected.size());
        }

        TEST_F(CalendarExecution, W4_E_AllScalarBindings)
        {
            using enum ScalarType;
            const ParameterDeclarations types{
                {"active",{boolean}}, {"n",{integer}}, {"ratio",{real}}, {"name",{text}},
                {"data",{binary}}, {"id",{uuid}}, {"start",{timestamp}}, {"span",{duration}},
                {"day",{date}}, {"clock",{time_of_day}}, {"level",{severity}}, {"optional",{integer,true}}};
            const auto plan = analyze_text(
                "time >= $start AND $active AND pid = $n AND $ratio > 0.1 AND hostname = $name "
                "AND blob = $data AND storage_id = $id AND time - $start < $span AND time.date = $day "
                "AND time = $clock AND severity >= $level AND ($optional = pid) IS NULL", types);
            append(1, utc(2026,12,1,10));
            ParameterValues values{
                {"active",Value{true}}, {"n",Value{23}}, {"ratio",Value{0.5}}, {"name",Value{"host"}},
                {"data",Value{Binary{std::byte{0},std::byte{1},std::byte{255}}}},
                {"id",Value{Uuid{0x0102030405060708,0x1112131415161718}}},
                {"start",Value{Timestamp{utc(2026,12,1)}}}, {"span",Value{Duration{day_ns}}},
                {"day",Value{Date{2026,12,1}}}, {"clock",Value{TimeOfDay::hms(10,0)}},
                {"level",Value{Severity::info}}, {"optional",Value{nullptr}}};
            auto db = reader();
            InitialRequest request{10};
            request.parameters = bind_parameters(plan, values);
            EXPECT_EQ(ids(pull(db, plan, request)), Ids{1});
            values[8].expression = Value{Date{2026,2,29}};
            EXPECT_THROW((void)bind_parameters(plan,values), SemanticError);
        }

    } // namespace

} // namespace logweaver::impl::query
