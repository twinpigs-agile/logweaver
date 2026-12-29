// File: tests/daemon/test_sqlitedatabase.cpp
#include "../../src/daemon/sqlitedatabase.hpp"
#include "../../src/daemon/collector.hpp"
#include "../../src/platform/clock.hpp"
#include "../ringbuffer/storage_fixture.hpp"

#include <gtest/gtest.h>
#include <sqlite3.h>

#include <array>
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
        db.store(id, 2, records);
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
                 .pid = maximum, .tid = maximum - 1, .hostname = "h\0ost"sv, .process = "p\0roc"sv,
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
        EXPECT_EQ(file.scalar("SELECT pid FROM events WHERE counter=1"), std::to_string(maximum));
        EXPECT_EQ(file.scalar("SELECT tid FROM events WHERE counter=1"), std::to_string(maximum - 1));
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


    TEST_F(SQLiteTest, UnsignedCountersTimestampsAndCheckpointOrder)
    {
        constexpr auto half = maximum / 2;
        {
            SQLiteDatabase db(directory);
            db.store(id, 0, snapshot({{.time_base = half}, {.time_base = half, .monotonic_ns = 1}}, half - 1));
            EXPECT_EQ(db.checkpoint(id, 0), half + 1);
            Sql edge(directory / "2262-04-11.db");
            EXPECT_EQ(edge.counters(), "9223372036854775807,09223372036854775808");
            EXPECT_EQ(edge.scalar("SELECT utc_ns FROM events ORDER BY utc_ns DESC LIMIT 1"),
                      "09223372036854775808");
            db.store(id, 0, snapshot({{.time_base = maximum, .monotonic_ns = maximum}}, maximum - 1));
            EXPECT_EQ(db.checkpoint(id, 0), maximum);
            Sql future(directory / "3139-02-09.db");
            EXPECT_EQ(future.scalar("SELECT time_base FROM events"), std::to_string(maximum));
            EXPECT_EQ(future.scalar("SELECT monotonic_ns FROM events"), std::to_string(maximum));
            EXPECT_EQ(future.scalar("SELECT utc_ns FROM events"), "36893488147419103230");
            EXPECT_EQ(future.counters(), std::to_string(maximum));
        }
        SQLiteDatabase reopened(directory);
        reopened.store(id, 0, snapshot({{.time_base = half}}, half - 1));
        EXPECT_EQ(reopened.checkpoint(id, 0), maximum);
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
