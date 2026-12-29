// File: tests/daemon/test_sqlitedatabase.cpp
#include "../../src/daemon/sqlitedatabase.hpp"
#include "../../src/daemon/collector.hpp"
#include "../../src/platform/clock.hpp"
#include "../ringbuffer/storage_fixture.hpp"

#include <gtest/gtest.h>
#include <sqlite3.h>

#include <array>
#include <chrono>
#include <limits>
#include <string>
#include <vector>


namespace logweaver::impl::daemon {

    namespace {

        namespace fs = std::filesystem;
        using namespace std::string_view_literals;
        constexpr auto id = fixture::metadata.storage_uuid;
        constexpr Uuid other{12, 34};
        constexpr timestamp_t day = 86'400'000'000'000;
        constexpr auto maximum = std::numeric_limits<counter_t>::max();
        constexpr auto limit = static_cast<counter_t>(std::numeric_limits<sqlite3_int64>::max());

        sqlite3_int64 now_ns()
        {
            using namespace std::chrono;
            return duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
        }

        // Independent connections inspect only committed data and can hold
        // real SQLite locks or add constraints to exercise error paths.
        class Sql {
        public:
            explicit Sql(const fs::path& path)
            {
                sqlite3* handle{};
                const auto name = path.u8string();
                const auto code = sqlite3_open_v2(reinterpret_cast<const char*>(name.c_str()), &handle,
                                                  SQLITE_OPEN_READWRITE, nullptr);
                db_.reset(handle);
                if (code != SQLITE_OK)
                    throw std::runtime_error("Could not open test database");
            }

            void exec(const char* sql)
            {
                if (sqlite3_exec(db_.get(), sql, nullptr, nullptr, nullptr) != SQLITE_OK)
                    throw std::runtime_error(sqlite3_errmsg(db_.get()));
            }

            std::string scalar(const char* sql)
            {
                sqlite3_stmt* raw{};
                if (sqlite3_prepare_v2(db_.get(), sql, -1, &raw, nullptr) != SQLITE_OK)
                    throw std::runtime_error(sqlite3_errmsg(db_.get()));
                const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(raw, sqlite3_finalize);
                if (sqlite3_step(raw) != SQLITE_ROW || sqlite3_column_type(raw, 0) == SQLITE_NULL)
                    throw std::runtime_error("Expected a non-null result");
                const auto* value = reinterpret_cast<const char*>(sqlite3_column_text(raw, 0));
                return std::string(value, static_cast<std::size_t>(sqlite3_column_bytes(raw, 0)));
            }

            std::string counters()
            {
                return scalar("SELECT coalesce(group_concat(counter), '') FROM (SELECT counter FROM events ORDER BY counter)");
            }

            sqlite3_int64 integer(const char* sql)
            {
                sqlite3_stmt* raw{};
                if (sqlite3_prepare_v2(db_.get(), sql, -1, &raw, nullptr) != SQLITE_OK)
                    throw std::runtime_error(sqlite3_errmsg(db_.get()));
                const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(raw, sqlite3_finalize);
                if (sqlite3_step(raw) != SQLITE_ROW || sqlite3_column_type(raw, 0) != SQLITE_INTEGER)
                    throw std::runtime_error("Expected an SQLite integer");
                return sqlite3_column_int64(raw, 0);
            }

        private:
            std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> db_{nullptr, sqlite3_close_v2};
        };


        class SQLiteTest : public ::testing::Test {
        protected:
            const fs::path root = fs::temp_directory_path() /
                ("LogWeaverSQLite" + std::to_string(platform::new_uuid().low));
            const fs::path directory = root / u8"logs-\u03bb";
            const fs::path metadata = directory / "metadata.db";
            const fs::path a = directory / "1970-01-01.db";
            const fs::path b = directory / "1970-01-02.db";
            const fs::path c = directory / "1970-01-03.db";
            bool created{};
            std::array<std::byte, 8192> copy{};

            void SetUp() override
            {
                created = fs::create_directory(root);
                ASSERT_TRUE(created);
            }

            void TearDown() override
            {
                if (created)
                    fs::remove_all(root);
            }

            RingSnapshot snapshot(std::initializer_list<LogEntry> entries, counter_t previous = 0)
            {
                constexpr std::array<std::uint64_t, 1> sizes{8192};
                std::vector<std::byte> memory(*RingBuffers::required_size(sizes));
                RingBuffers rings{memory};
                EXPECT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
                fixture::counter(memory, previous);
                for (const auto& entry : entries)
                    EXPECT_TRUE(rings.write(0, entry));
                auto result = rings.buffer(0)->snapshot_after({}, copy);
                EXPECT_TRUE(result);
                EXPECT_EQ(result.snapshot.validate(), RingError::none);
                EXPECT_EQ(result.snapshot.size(), entries.size());
                return result.snapshot;
            }
        };

    } // namespace


    TEST_F(SQLiteTest, EmptyAndInvalidCapacity)
    {
        EXPECT_THROW((SQLiteDatabase{directory, {.max_open_databases = 0}}), std::invalid_argument);
        SQLiteDatabase db(directory);
        EXPECT_EQ(db.checkpoint(id, 0), 0u);
        db.store(id, 0, snapshot({}));
        EXPECT_TRUE(fs::exists(metadata));
        EXPECT_FALSE(fs::exists(a));
        EXPECT_EQ(Sql(metadata).scalar("SELECT count(*) FROM checkpoints"), "0");
    }


    TEST_F(SQLiteTest, RoutesEachEventByUtcIncludingLateEventsMidnightAndLeapDay)
    {
        SQLiteDatabase db(directory);
        const auto records = snapshot({
            {.time_base = 4'102'444'800'000'000'000ULL},
            {.time_base = day - 1, .monotonic_ns = 1},
            {.time_base = day - 1},
            {.time_base = 951'782'400'000'000'000ULL},
            {.monotonic_ns = day + 123},
            {.time_base = 1}
        });
        const auto before = now_ns();
        db.store(id, 2, records);
        const auto after = now_ns();
        const auto received = Sql(a).integer("SELECT received_ns FROM events WHERE counter=3");
        EXPECT_GE(received, before);
        EXPECT_LE(received, after);
        EXPECT_EQ(Sql(b).integer("SELECT received_ns FROM events WHERE counter=5"), received);
        EXPECT_EQ(Sql(directory / "2100-01-01.db").integer("SELECT received_ns FROM events"), received);
        EXPECT_EQ(Sql(a).integer("SELECT count(DISTINCT received_ns) FROM events"), 1);
        EXPECT_EQ(Sql(a).integer("SELECT count(*) FROM events WHERE ring=2"), 2);
        EXPECT_EQ(Sql(a).counters(), "3,6");
        EXPECT_EQ(Sql(b).counters(), "2,5");
        EXPECT_EQ(Sql(directory / "2000-02-29.db").counters(), "4");
        EXPECT_EQ(Sql(directory / "2100-01-01.db").counters(), "1");
        EXPECT_EQ(Sql(b).scalar("SELECT utc_ns FROM events WHERE counter=5"), "86400000000123");
        EXPECT_EQ(Sql(a).scalar("SELECT name FROM pragma_index_info('events_utc_ns')"), "utc_ns");
        EXPECT_EQ(db.checkpoint(id, 2), 6u);
    }


    TEST_F(SQLiteTest, AllFieldsAndBinaryLengthsSurviveReopen)
    {
        const std::array payload{std::byte{0}, std::byte{255}, std::byte{1}, std::byte{0}};
        {
            SQLiteDatabase db(directory);
            db.store(id, 3, snapshot({
                {.severity = Severity::warning, .time_base = 41, .monotonic_ns = 123,
                 .pid = limit, .tid = limit - 1, .hostname = "h\0ost"sv, .process = "p\0roc"sv,
                 .tag = "t\0ag"sv, .message = "m\0sg\0"sv, .format = "bin\0ary"sv, .blob = payload},
                {}
            }));
        }
        Sql file(a);
        EXPECT_EQ(file.scalar("SELECT hex(storage_id) FROM events WHERE counter=1"),
                  "0123456789ABCDEFFEDCBA9876543210");
        EXPECT_EQ(file.scalar("SELECT time_base FROM events WHERE counter=1"), "41");
        EXPECT_EQ(file.scalar("SELECT monotonic_ns FROM events WHERE counter=1"), "123");
        EXPECT_EQ(file.scalar("SELECT utc_ns FROM events WHERE counter=1"), "164");
        EXPECT_EQ(file.scalar("SELECT severity FROM events WHERE counter=1"),
                  std::to_string(static_cast<int>(Severity::warning)));
        EXPECT_EQ(file.integer("SELECT pid FROM events WHERE counter=1"), limit);
        EXPECT_EQ(file.integer("SELECT tid FROM events WHERE counter=1"), limit - 1);
        EXPECT_EQ(file.integer("SELECT ring FROM events WHERE counter=1"), 3);
        EXPECT_EQ(file.integer("SELECT count(*) FROM pragma_table_info('events') "
                               "WHERE type='INTEGER' AND [notnull]=1"), 9);
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM pragma_table_info('checkpoints') "
                                        "WHERE type='INTEGER' AND [notnull]=1"), 2);
        EXPECT_EQ(file.scalar("SELECT hostname FROM events WHERE counter=1"), "h\0ost"sv);
        EXPECT_EQ(file.scalar("SELECT process FROM events WHERE counter=1"), "p\0roc"sv);
        EXPECT_EQ(file.scalar("SELECT tag FROM events WHERE counter=1"), "t\0ag"sv);
        EXPECT_EQ(file.scalar("SELECT message FROM events WHERE counter=1"), "m\0sg\0"sv);
        EXPECT_EQ(file.scalar("SELECT format FROM events WHERE counter=1"), "bin\0ary"sv);
        EXPECT_EQ(file.scalar("SELECT hex(blob) FROM events WHERE counter=1"), "00FF0100");
        EXPECT_EQ(file.scalar("SELECT typeof(blob)||length(blob)||typeof(message)||length(message) "
                              "FROM events WHERE counter=2"), "blob0text0");
        SQLiteDatabase reopened(directory);
        EXPECT_EQ(reopened.checkpoint(id, 3), 2u);
        EXPECT_EQ(reopened.checkpoint(other, 3), 0u);
        EXPECT_EQ(reopened.checkpoint(id, 0), 0u);
    }


    TEST_F(SQLiteTest, LargestSignedCounterAndUtcTimestampAreValid)
    {
        {
            SQLiteDatabase db(directory);
            db.store(id, 0, snapshot({{.time_base = limit - 1, .monotonic_ns = 1}}, limit - 1));
            EXPECT_EQ(db.checkpoint(id, 0), limit);
            Sql edge(directory / "2262-04-11.db");
            EXPECT_EQ(edge.integer("SELECT counter FROM events"), limit);
            EXPECT_EQ(edge.integer("SELECT utc_ns FROM events"), limit);
            EXPECT_EQ(edge.integer("SELECT severity FROM events"), static_cast<int>(Severity::info));
            EXPECT_EQ(Sql(metadata).integer("SELECT counter FROM checkpoints"), limit);
        }
        SQLiteDatabase reopened(directory);
        reopened.store(id, 0, snapshot({{}}));
        EXPECT_EQ(reopened.checkpoint(id, 0), limit);
    }


    TEST_F(SQLiteTest, InvalidKeysFailBeforeAnyEventOrCheckpointCanCommit)
    {
        SQLiteDatabase db(directory, {.max_open_databases = 1});
        db.store(id, 2, snapshot({{}}));
        const auto records = snapshot({{}, {.time_base = day}, {.time_base = 2 * day}}, limit - 2);
        EXPECT_THROW(db.store(id, 2, records), std::overflow_error);
        EXPECT_THROW(db.store(id, 2, snapshot({{}}, maximum - 1)), std::overflow_error);
        EXPECT_EQ(db.checkpoint(id, 2), 1u);
        EXPECT_EQ(Sql(a).counters(), "1");
        EXPECT_FALSE(fs::exists(b));
        EXPECT_FALSE(fs::exists(c));
        if constexpr (sizeof(std::size_t) == 8) {
            constexpr auto bad_ring = std::numeric_limits<std::size_t>::max();
            EXPECT_THROW(db.store(id, bad_ring, snapshot({{}}, 1)), std::overflow_error);
            EXPECT_THROW(static_cast<void>(db.checkpoint(id, bad_ring)), std::overflow_error);
        }
        Sql(metadata).exec("UPDATE checkpoints SET counter=-1");
        EXPECT_THROW(static_cast<void>(db.checkpoint(id, 2)), std::runtime_error);
    }


    TEST_F(SQLiteTest, UnrepresentableIdsBecomeOneDiagnosticInTheOriginalDay)
    {
        SQLiteDatabase db(directory);
        const auto records = snapshot({
            {.time_base = 17, .monotonic_ns = 2, .pid = maximum, .tid = 23,
             .hostname = "host", .process = "source", .tag = "original", .message = "old",
             .format = "bin", .blob = as_blob("abc")},
            {.pid = 7, .tid = limit + 1},
            {.pid = maximum, .tid = maximum - 1},
            {.severity = Severity::error, .tag = "normal", .message = "kept"}
        });
        const auto before = copy;
        db.store(id, 5, records);
        db.store(id, 5, records);
        EXPECT_EQ(copy, before);
        EXPECT_EQ(db.checkpoint(id, 5), 4u);
        Sql file(a);
        EXPECT_EQ(file.counters(), "1,2,3,4");
        EXPECT_EQ(file.integer("SELECT count(*) FROM events WHERE severity=0 AND tag='logweaverd' "
                               "AND ring=5 AND hex(storage_id)='0123456789ABCDEFFEDCBA9876543210'"), 3);
        EXPECT_EQ(file.integer("SELECT count(*) FROM events WHERE counter=1 AND time_base=17 "
                               "AND monotonic_ns=2 AND utc_ns=19 AND pid=0 AND tid=23 AND hostname='host' "
                               "AND process='source' AND format='bin' AND hex(blob)='616263'"), 1);
        EXPECT_EQ(file.integer("SELECT pid FROM events WHERE counter=2"), 7);
        EXPECT_EQ(file.integer("SELECT tid FROM events WHERE counter=2"), 0);
        const auto first = file.scalar("SELECT message FROM events WHERE counter=1");
        EXPECT_NE(first.find("pid=18446744073709551615"), std::string::npos);
        EXPECT_NE(first.find("signed 64-bit"), std::string::npos);
        EXPECT_NE(file.scalar("SELECT message FROM events WHERE counter=2").find("tid=9223372036854775808"),
                  std::string::npos);
        const auto both = file.scalar("SELECT message FROM events WHERE counter=3");
        EXPECT_NE(both.find("pid=18446744073709551615"), std::string::npos);
        EXPECT_NE(both.find("tid=18446744073709551614"), std::string::npos);
        EXPECT_EQ(file.scalar("SELECT message FROM events WHERE counter=4 AND tag='normal'"), "kept");
        EXPECT_EQ(file.integer("SELECT count(DISTINCT received_ns) FROM events"), 1);
    }


    TEST_F(SQLiteTest, InvalidTimeUsesTheSharedReceptionSampleAndItsUtcDay)
    {
        SQLiteDatabase db(directory);
        const auto records = snapshot({
            {.time_base = maximum, .monotonic_ns = 19, .pid = 11, .tid = 22},
            {.time_base = 7, .monotonic_ns = maximum},
            {.time_base = limit, .monotonic_ns = 1},
            {.time_base = maximum, .monotonic_ns = maximum, .pid = maximum},
            {.message = "after"}
        });
        const auto before = now_ns();
        db.store(id, 6, records);
        const auto after = now_ns();
        EXPECT_EQ(db.checkpoint(id, 6), 5u);
        Sql valid(a);
        EXPECT_EQ(valid.counters(), "5");
        const auto received = valid.integer("SELECT received_ns FROM events");
        EXPECT_GE(received, before);
        EXPECT_LE(received, after);
        const auto filename = valid.scalar("SELECT date(received_ns/1000000000,'unixepoch')||'.db' FROM events");
        Sql file(directory / filename);
        EXPECT_EQ(file.counters(), "1,2,3,4");
        EXPECT_EQ(file.integer("SELECT count(*) FROM events WHERE severity=0 AND tag='logweaverd' "
                               "AND utc_ns=received_ns AND ring=6"), 4);
        EXPECT_EQ(file.integer("SELECT min(received_ns) FROM events"), received);
        EXPECT_EQ(file.integer("SELECT max(received_ns) FROM events"), received);
        EXPECT_EQ(file.integer("SELECT count(*) FROM events WHERE counter=1 AND time_base=0 "
                               "AND monotonic_ns=19 AND pid=11 AND tid=22"), 1);
        EXPECT_EQ(file.integer("SELECT count(*) FROM events WHERE counter=2 AND time_base=7 "
                               "AND monotonic_ns=0"), 1);
        EXPECT_EQ(file.integer("SELECT time_base FROM events WHERE counter=3"), limit);
        EXPECT_EQ(file.integer("SELECT monotonic_ns FROM events WHERE counter=3"), 1);
        EXPECT_NE(file.scalar("SELECT message FROM events WHERE counter=1").find("time_base=18446744073709551615"),
                  std::string::npos);
        EXPECT_NE(file.scalar("SELECT message FROM events WHERE counter=2").find("monotonic_ns=18446744073709551615"),
                  std::string::npos);
        EXPECT_NE(file.scalar("SELECT message FROM events WHERE counter=3").find("utc_ns=9223372036854775808"),
                  std::string::npos);
        const auto message = file.scalar("SELECT message FROM events WHERE counter=4");
        EXPECT_NE(message.find("time_base="), std::string::npos);
        EXPECT_NE(message.find("monotonic_ns="), std::string::npos);
        EXPECT_NE(message.find("pid="), std::string::npos);
    }


    TEST_F(SQLiteTest, ReceptionIdentityRollsBackWithTheDiagnostic)
    {
        SQLiteDatabase db(directory);
        const auto records = snapshot({{.time_base = maximum}, {.time_base = 2 * day}});
        ASSERT_TRUE(fs::create_directory(c));
        EXPECT_THROW(db.store(id, 0, records), std::runtime_error);
        EXPECT_EQ(db.checkpoint(id, 0), 0u);
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM reception_routed"), 0);
        ASSERT_TRUE(fs::remove(c));
        db.store(id, 0, records);
        EXPECT_EQ(db.checkpoint(id, 0), 2u);
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM reception_routed"), 1);
        EXPECT_EQ(Sql(c).counters(), "2");
        const auto filename = Sql(c).scalar("SELECT date(received_ns/1000000000,'unixepoch')||'.db' FROM events");
        EXPECT_EQ(Sql(directory / filename).counters(), "1");
    }


    TEST_F(SQLiteTest, RetryOnAnotherUtcDayAfterCheckpointFailureDoesNotDuplicateDiagnostic)
    {
        const auto records = snapshot({{.monotonic_ns = maximum}});
        {
            SQLiteDatabase db(directory);
            Sql meta(metadata);
            meta.exec("CREATE TRIGGER fail BEFORE INSERT ON checkpoints BEGIN SELECT RAISE(ABORT,'test'); END");
            EXPECT_THROW(db.store(id, 2, records), std::runtime_error);
            EXPECT_EQ(db.checkpoint(id, 2), 0u);
            meta.exec("DROP TRIGGER fail");
        }

        // Model a transaction committed on a prior date without changing the OS clock.
        fs::path original;
        for (const auto& entry : fs::directory_iterator(directory))
            if (entry.path().extension() == ".db" && entry.path() != metadata)
                original = entry.path();
        ASSERT_FALSE(original.empty());
        ASSERT_EQ(Sql(original).counters(), "1");
        fs::rename(original, a);
        Sql(a).exec("UPDATE events SET received_ns=123, utc_ns=123");

        SQLiteDatabase reopened(directory);
        reopened.store(id, 2, records);
        EXPECT_EQ(reopened.checkpoint(id, 2), 1u);
        EXPECT_EQ(Sql(a).counters(), "1");
        EXPECT_EQ(Sql(a).integer("SELECT received_ns FROM events"), 123);
        // The same counter in another storage must remain independent.
        reopened.store(other, 2, records);
        EXPECT_EQ(reopened.checkpoint(other, 2), 1u);
        sqlite3_int64 total{};
        for (const auto& entry : fs::directory_iterator(directory))
            if (entry.path().extension() == ".db" && entry.path() != metadata)
                total += Sql(entry.path()).integer("SELECT count(*) FROM events");
        EXPECT_EQ(total, 2);
    }


    TEST_F(SQLiteTest, DiagnosticRollsBackWithOtherRowsAndRetriesOnce)
    {
        SQLiteDatabase db(directory);
        db.store(id, 1, snapshot({{}}));
        Sql file(a);
        file.exec("CREATE TRIGGER fail BEFORE INSERT ON events WHEN new.counter=4 "
                  "BEGIN SELECT RAISE(ABORT,'test'); END");
        const auto records = snapshot({{}, {.pid = maximum}, {}}, 1);
        EXPECT_THROW(db.store(id, 1, records), std::runtime_error);
        EXPECT_EQ(file.counters(), "1");
        EXPECT_EQ(db.checkpoint(id, 1), 1u);
        file.exec("DROP TRIGGER fail");
        db.store(id, 1, records);
        db.store(id, 1, records);
        EXPECT_EQ(file.counters(), "1,2,3,4");
        EXPECT_EQ(file.integer("SELECT counter FROM events WHERE tag='logweaverd'"), 3);
        EXPECT_EQ(db.checkpoint(id, 1), 4u);
    }


    TEST_F(SQLiteTest, CollectorDoesNotSendDiagnosticsBackIntoStorage)
    {
        constexpr std::array<std::uint64_t, 2> sizes{4096, 2048};
        Storage storage(root / "events.lw", sizes);
        const auto uuid = storage.lock()->metadata()->storage_uuid;
        ASSERT_TRUE(storage.lock()->write(1, {.pid = maximum}));
        ASSERT_TRUE(storage.lock()->write(1, {.message = "normal"}));
        SQLiteDatabase db(directory);
        Collector collector(storage, db);
        collector.collect_once();
        collector.collect_once();
        EXPECT_EQ(db.checkpoint(uuid, 1), 2u);
        EXPECT_EQ(storage.lock()->counter(), 2u);
        EXPECT_EQ(storage.lock()->buffer(0)->count(), 0u);
        EXPECT_EQ(storage.lock()->buffer(1)->first()->record.pid(), maximum);
        EXPECT_EQ(Sql(a).integer("SELECT count(*) FROM events WHERE counter=1 AND severity=0 AND ring=1"), 1);
        EXPECT_EQ(Sql(a).scalar("SELECT message FROM events WHERE counter=2"), "normal");
    }


    TEST_F(SQLiteTest, RetryAfterRestartAndOlderCheckpointAreIdempotent)
    {
        const auto records = snapshot({{}, {.time_base = day}, {}});
        {
            SQLiteDatabase db(directory);
            db.store(id, 4, records);
        }
        SQLiteDatabase reopened(directory);
        EXPECT_EQ(reopened.checkpoint(id, 4), 3u);
        reopened.store(id, 4, records);
        reopened.store(other, 4, records);
        reopened.store(id, 4, snapshot({{}}));
        EXPECT_EQ(Sql(a).counters(), "1,1,3,3");
        EXPECT_EQ(Sql(b).counters(), "2,2");
        EXPECT_EQ(reopened.checkpoint(id, 4), 3u);
        EXPECT_EQ(reopened.checkpoint(other, 4), 3u);
        EXPECT_EQ(reopened.checkpoint(id, 3), 0u);
    }


    TEST_F(SQLiteTest, LeastRecentlyUsedFileCommitsBeforeEvictionAndCanReopen)
    {
        SQLiteDatabase db(directory, {.max_open_databases = 2});
        // A, B, A makes B the victim when opening C fails.
        ASSERT_TRUE(fs::create_directory(c));
        const auto records = snapshot({{}, {.time_base = day}, {}, {.time_base = 2 * day}, {.time_base = day}});
        EXPECT_THROW(db.store(id, 0, records), std::runtime_error);
        EXPECT_EQ(db.checkpoint(id, 0), 0u);
        EXPECT_EQ(Sql(a).counters(), "");
        EXPECT_EQ(Sql(b).counters(), "2");

        ASSERT_TRUE(fs::remove(c));
        db.store(id, 0, records);
        EXPECT_EQ(Sql(a).counters(), "1,3");
        EXPECT_EQ(Sql(b).counters(), "2,5");
        EXPECT_EQ(Sql(c).counters(), "4");
        EXPECT_EQ(db.checkpoint(id, 0), 5u);
    }


    TEST_F(SQLiteTest, IdleEvictionCommitsOnlyExpiredFiles)
    {
        SQLiteDatabase db(directory, {.max_open_databases = 16, .max_idle_events = 1});
        ASSERT_TRUE(fs::create_directory(c));
        const auto records = snapshot({{}, {.time_base = day}, {.time_base = 2 * day}, {}});
        EXPECT_THROW(db.store(id, 0, records), std::runtime_error);
        // Only A has been idle for more than one event.
        EXPECT_EQ(Sql(a).counters(), "1");
        EXPECT_EQ(Sql(b).counters(), "");
        EXPECT_EQ(db.checkpoint(id, 0), 0u);
        ASSERT_TRUE(fs::remove(c));
        db.store(id, 0, records);
        EXPECT_EQ(Sql(a).counters(), "1,4");
        EXPECT_EQ(Sql(b).counters(), "2");
        EXPECT_EQ(Sql(c).counters(), "3");
        EXPECT_EQ(db.checkpoint(id, 0), 4u);
    }


    TEST_F(SQLiteTest, CommitFailureRollsBackOpenTransactionsAndAllowsRetry)
    {
        SQLiteDatabase db(directory);
        db.store(id, 1, snapshot({{}}));
        const auto records = snapshot({{}, {.time_base = day}}, 1);
        {
            Sql reader(a);
            reader.exec("BEGIN; SELECT * FROM events");
            // B commits first. A can write but cannot commit under the reader.
            EXPECT_THROW(db.store(id, 1, records), std::runtime_error);
            EXPECT_EQ(db.checkpoint(id, 1), 1u);
            EXPECT_EQ(Sql(b).counters(), "3");
            EXPECT_EQ(reader.counters(), "1");
        }
        EXPECT_EQ(Sql(a).counters(), "1");
        db.store(id, 1, records);
        EXPECT_EQ(Sql(a).counters(), "1,2");
        EXPECT_EQ(Sql(b).counters(), "3");
        EXPECT_EQ(db.checkpoint(id, 1), 3u);
    }


    TEST_F(SQLiteTest, MetadataFailureAfterDailyCommitsIsRetryable)
    {
        SQLiteDatabase db(directory, {.max_open_databases = 1});
        db.store(id, 0, snapshot({{}}));
        Sql meta(metadata);
        meta.exec("CREATE TRIGGER fail BEFORE UPDATE ON checkpoints BEGIN SELECT RAISE(ABORT,'test'); END");
        const auto records = snapshot({{.time_base = day}, {}}, 1);
        EXPECT_THROW(db.store(id, 0, records), std::runtime_error);
        EXPECT_EQ(db.checkpoint(id, 0), 1u);
        EXPECT_EQ(Sql(a).counters(), "1,3");
        EXPECT_EQ(Sql(b).counters(), "2");

        meta.exec("DROP TRIGGER fail");
        db.store(id, 0, records);
        EXPECT_EQ(Sql(a).counters(), "1,3");
        EXPECT_EQ(Sql(b).counters(), "2");
        EXPECT_EQ(db.checkpoint(id, 0), 3u);
    }


    TEST_F(SQLiteTest, OnlyIdentityConflictsAreIgnored)
    {
        SQLiteDatabase db(directory);
        db.store(id, 0, snapshot({{.message = "first"}}));
        Sql file(a);
        file.exec("CREATE UNIQUE INDEX unique_message ON events(message)");
        const auto records = snapshot({{.message = "first"}, {.message = "second"}, {.message = "first"}});
        EXPECT_THROW(db.store(id, 0, records), std::runtime_error);
        EXPECT_EQ(file.counters(), "1");
        EXPECT_EQ(db.checkpoint(id, 0), 1u);
        file.exec("DROP INDEX unique_message");
        db.store(id, 0, records);
        EXPECT_EQ(file.counters(), "1,2,3");
        EXPECT_EQ(db.checkpoint(id, 0), 3u);
    }


    TEST_F(SQLiteTest, CollectorRestartsFromIndependentPersistentCheckpoints)
    {
        constexpr std::array<std::uint64_t, 2> sizes{4096, 2048};
        Storage storage(root / "events.lw", sizes);
        const auto uuid = storage.lock()->metadata()->storage_uuid;
        ASSERT_TRUE(storage.lock()->write(0, {.time_base = day}));
        ASSERT_TRUE(storage.lock()->write(1, {}));
        {
            SQLiteDatabase db(directory);
            Collector collector(storage, db);
            collector.collect_once();
            EXPECT_EQ(db.checkpoint(uuid, 0), 1u);
            EXPECT_EQ(db.checkpoint(uuid, 1), 2u);
        }
        ASSERT_TRUE(storage.lock()->write(0, {}));
        SQLiteDatabase reopened(directory);
        Collector resumed(storage, reopened);
        resumed.collect_once();
        EXPECT_EQ(reopened.checkpoint(uuid, 0), 3u);
        EXPECT_EQ(reopened.checkpoint(uuid, 1), 2u);
        EXPECT_EQ(Sql(a).counters(), "2,3");
        EXPECT_EQ(Sql(b).counters(), "1");
    }

} // namespace logweaver::impl::daemon
