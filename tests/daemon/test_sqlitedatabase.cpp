// File: tests/daemon/test_sqlitedatabase.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "sql.hpp"
#include "../../src/daemon/sqlitedatabase.hpp"
#include "../../src/daemon/collector.hpp"
#include "../../src/platform/clock.hpp"
#include "../ringbuffer/storage_fixture.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <fstream>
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
        EXPECT_EQ(db.checkpoint(id, 0).counter, 0u);
        db.store(id, 0, snapshot({}));
        EXPECT_TRUE(fs::exists(metadata));
        EXPECT_FALSE(fs::exists(a));
        EXPECT_EQ(Sql(metadata).scalar("SELECT count(*) FROM checkpoints"), "0");
        EXPECT_EQ(Sql(metadata).scalar("SELECT group_concat(name) FROM "
                                       "(SELECT name FROM sqlite_schema WHERE type='table' ORDER BY name)"),
                  "catalog_state,checkpoints,partition_catalog,reception_routed");
        EXPECT_FALSE(db.event_crc(id, 1));
        EXPECT_EQ(db.maximum_counter(id), 0u);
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
        EXPECT_EQ(db.checkpoint(id, 2).counter, 6u);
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
                               "WHERE type='INTEGER' AND [notnull]=1"), 10);
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM pragma_table_info('checkpoints') "
                                        "WHERE type='INTEGER' AND [notnull]=1"), 3);
        EXPECT_EQ(file.scalar("SELECT hostname FROM events WHERE counter=1"), "h\0ost"sv);
        EXPECT_EQ(file.scalar("SELECT process FROM events WHERE counter=1"), "p\0roc"sv);
        EXPECT_EQ(file.scalar("SELECT tag FROM events WHERE counter=1"), "t\0ag"sv);
        EXPECT_EQ(file.scalar("SELECT message FROM events WHERE counter=1"), "m\0sg\0"sv);
        EXPECT_EQ(file.scalar("SELECT format FROM events WHERE counter=1"), "bin\0ary"sv);
        EXPECT_EQ(file.scalar("SELECT hex(blob) FROM events WHERE counter=1"), "00FF0100");
        EXPECT_EQ(file.scalar("SELECT typeof(blob)||length(blob)||typeof(message)||length(message) "
                              "FROM events WHERE counter=2"), "blob0text0");
        SQLiteDatabase reopened(directory);
        EXPECT_EQ(reopened.checkpoint(id, 3).counter, 2u);
        EXPECT_EQ(reopened.checkpoint(other, 3).counter, 0u);
        EXPECT_EQ(reopened.checkpoint(id, 0).counter, 0u);
    }


    TEST_F(SQLiteTest, LargestSignedCounterAndUtcTimestampAreValid)
    {
        {
            SQLiteDatabase db(directory);
            db.store(id, 0, snapshot({{.time_base = limit - 1, .monotonic_ns = 1}}, limit - 1));
            EXPECT_EQ(db.checkpoint(id, 0).counter, limit);
            Sql edge(directory / "2262-04-11.db");
            EXPECT_EQ(edge.integer("SELECT counter FROM events"), limit);
            EXPECT_EQ(edge.integer("SELECT utc_ns FROM events"), limit);
            EXPECT_EQ(edge.integer("SELECT severity FROM events"), static_cast<int>(Severity::info));
            EXPECT_EQ(Sql(metadata).integer("SELECT counter FROM checkpoints"), limit);
        }
        SQLiteDatabase reopened(directory);
        reopened.store(id, 0, snapshot({{}}));
        EXPECT_EQ(reopened.checkpoint(id, 0).counter, limit);
    }


    TEST_F(SQLiteTest, PartitionBoundsAreHalfOpenAndIncludeTheLastRepresentableNanosecond)
    {
        constexpr auto last_start = limit - limit % day;
        const auto records = snapshot({{}, {.time_base = day - 1}, {.time_base = day},
                                       {.time_base = last_start - 1}, {.time_base = last_start},
                                       {.time_base = limit}});
        const auto verify = [&](SQLiteDatabase& db) {
            Sql meta(metadata);
            EXPECT_EQ(meta.integer("SELECT count(*) FROM partition_catalog"), 4);
            EXPECT_EQ(meta.integer("SELECT count(*) FROM partition_catalog WHERE partition_id=time_from"), 4);
            EXPECT_EQ(meta.integer("SELECT time_to FROM partition_catalog WHERE time_from=0"), day);
            EXPECT_EQ(meta.integer("SELECT time_to FROM partition_catalog WHERE time_from=86400000000000"), day * 2);
            EXPECT_EQ(meta.integer("SELECT time_to FROM partition_catalog WHERE min_counter=4"), last_start);
            EXPECT_EQ(meta.integer("SELECT time_from FROM partition_catalog WHERE time_to IS NULL"), last_start);
            EXPECT_EQ(meta.integer("SELECT count(*) FROM partition_catalog WHERE time_to IS NULL"), 1);
            EXPECT_EQ(Sql(a).counters(), "1,2");
            EXPECT_EQ(Sql(b).counters(), "3");
            EXPECT_EQ(Sql(directory / "2262-04-10.db").counters(), "4");
            EXPECT_EQ(Sql(directory / "2262-04-11.db").counters(), "5,6");
            EXPECT_EQ(db.maximum_counter(id), 6u);
            for (const auto record : records)
                EXPECT_EQ(db.event_crc(id, record.counter()), record.crc());
        };
        {
            SQLiteDatabase db(directory, {.max_open_databases = 1});
            db.store(id, 0, records);
            verify(db);
        }
        SQLiteDatabase reopened(directory);
        verify(reopened);
        reopened.rebuild_catalog();
        verify(reopened);
    }


    TEST_F(SQLiteTest, InvalidKeysFailBeforeAnyEventOrCheckpointCanCommit)
    {
        SQLiteDatabase db(directory, {.max_open_databases = 1});
        db.store(id, 2, snapshot({{}}));
        const auto records = snapshot({{}, {.time_base = day}, {.time_base = 2 * day}}, limit - 2);
        EXPECT_THROW(db.store(id, 2, records), std::overflow_error);
        EXPECT_THROW(db.store(id, 2, snapshot({{}}, maximum - 1)), std::overflow_error);
        EXPECT_EQ(db.checkpoint(id, 2).counter, 1u);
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
        EXPECT_EQ(db.checkpoint(id, 5).counter, 4u);
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM reception_routed"), 0);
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
        EXPECT_EQ(db.checkpoint(id, 6).counter, 5u);
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM reception_routed"), 4);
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
        EXPECT_EQ(db.checkpoint(id, 0).counter, 0u);
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM reception_routed"), 0);
        ASSERT_TRUE(fs::remove(c));
        db.store(id, 0, records);
        EXPECT_EQ(db.checkpoint(id, 0).counter, 2u);
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM reception_routed"), 1);
        EXPECT_EQ(Sql(metadata).integer("SELECT record_crc FROM reception_routed WHERE counter=1"),
                  records.front().crc());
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
            EXPECT_EQ(db.checkpoint(id, 2).counter, 0u);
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
        // The test moved an already committed file outside the backend.
        reopened.rebuild_catalog();
        reopened.store(id, 2, records);
        EXPECT_EQ(reopened.checkpoint(id, 2).counter, 1u);
        EXPECT_EQ(Sql(a).counters(), "1");
        EXPECT_EQ(Sql(a).integer("SELECT received_ns FROM events"), 123);
        EXPECT_EQ(Sql(metadata).integer("SELECT partition_id FROM partition_catalog"), 0);
        // The same counter in another storage must remain independent.
        reopened.store(other, 2, records);
        EXPECT_EQ(reopened.checkpoint(other, 2).counter, 1u);
        const auto saved = reopened.checkpoint(id, 2);
        EXPECT_THROW(reopened.store(id, 2, snapshot({{.time_base = maximum, .message = "conflict"}, {}})),
                     ConsistencyError);
        EXPECT_EQ(reopened.checkpoint(id, 2), saved);
        EXPECT_EQ(reopened.event_crc(id, 1), saved.record_crc);
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM reception_routed"), 2);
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
        EXPECT_EQ(db.checkpoint(id, 1).counter, 1u);
        file.exec("DROP TRIGGER fail");
        db.store(id, 1, records);
        db.store(id, 1, records);
        EXPECT_EQ(file.counters(), "1,2,3,4");
        EXPECT_EQ(file.integer("SELECT counter FROM events WHERE tag='logweaverd'"), 3);
        EXPECT_EQ(db.checkpoint(id, 1).counter, 4u);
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
        EXPECT_EQ(db.checkpoint(uuid, 1).counter, 2u);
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
        EXPECT_EQ(reopened.checkpoint(id, 4).counter, 3u);
        reopened.store(id, 4, records);
        reopened.store(other, 4, records);
        reopened.store(id, 4, snapshot({{}}));
        EXPECT_EQ(Sql(a).counters(), "1,1,3,3");
        EXPECT_EQ(Sql(b).counters(), "2,2");
        EXPECT_EQ(reopened.checkpoint(id, 4).counter, 3u);
        EXPECT_EQ(reopened.checkpoint(other, 4).counter, 3u);
        EXPECT_EQ(reopened.checkpoint(id, 3).counter, 0u);
    }


    TEST_F(SQLiteTest, LeastRecentlyUsedFileCommitsBeforeEvictionAndCanReopen)
    {
        SQLiteDatabase db(directory, {.max_open_databases = 2});
        // A, B, A makes B the victim when opening C fails.
        ASSERT_TRUE(fs::create_directory(c));
        const auto records = snapshot({{}, {.time_base = day}, {}, {.time_base = 2 * day}, {.time_base = day}});
        EXPECT_THROW(db.store(id, 0, records), std::runtime_error);
        EXPECT_EQ(db.checkpoint(id, 0).counter, 0u);
        EXPECT_EQ(Sql(a).counters(), "");
        EXPECT_EQ(Sql(b).counters(), "2");
        EXPECT_EQ(db.maximum_counter(id), 2u);
        EXPECT_FALSE(db.event_crc(id, 1));
        EXPECT_EQ(db.event_crc(id, 2), (*std::next(records.begin())).crc());

        ASSERT_TRUE(fs::remove(c));
        db.store(id, 0, records);
        EXPECT_EQ(Sql(a).counters(), "1,3");
        EXPECT_EQ(Sql(b).counters(), "2,5");
        EXPECT_EQ(Sql(c).counters(), "4");
        EXPECT_EQ(db.checkpoint(id, 0).counter, 5u);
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
        EXPECT_EQ(db.checkpoint(id, 0).counter, 0u);
        EXPECT_EQ(db.maximum_counter(id), 1u);
        EXPECT_EQ(db.event_crc(id, 1), records.front().crc());
        EXPECT_FALSE(db.event_crc(id, 2));
        ASSERT_TRUE(fs::remove(c));
        db.store(id, 0, records);
        EXPECT_EQ(Sql(a).counters(), "1,4");
        EXPECT_EQ(Sql(b).counters(), "2");
        EXPECT_EQ(Sql(c).counters(), "3");
        EXPECT_EQ(db.checkpoint(id, 0).counter, 4u);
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
            EXPECT_EQ(db.checkpoint(id, 1).counter, 1u);
            EXPECT_EQ(Sql(b).counters(), "3");
            EXPECT_EQ(reader.counters(), "1");
            EXPECT_EQ(db.maximum_counter(id), 3u);
            EXPECT_EQ(Sql(metadata).integer("SELECT max_counter FROM partition_catalog WHERE partition_id=0"), 1);
            EXPECT_FALSE(db.event_crc(id, 2));
        }
        EXPECT_EQ(Sql(a).counters(), "1");
        db.store(id, 1, records);
        EXPECT_EQ(Sql(a).counters(), "1,2");
        EXPECT_EQ(Sql(b).counters(), "3");
        EXPECT_EQ(db.checkpoint(id, 1).counter, 3u);
    }


    TEST_F(SQLiteTest, MetadataFailureAfterPartitionCommitsIsRetryable)
    {
        SQLiteDatabase db(directory, {.max_open_databases = 1});
        db.store(id, 0, snapshot({{}}));
        Sql meta(metadata);
        meta.exec("CREATE TRIGGER fail BEFORE UPDATE ON checkpoints BEGIN SELECT RAISE(ABORT,'test'); END");
        const auto records = snapshot({{.time_base = day}, {}}, 1);
        EXPECT_THROW(db.store(id, 0, records), std::runtime_error);
        EXPECT_EQ(db.checkpoint(id, 0).counter, 1u);
        EXPECT_EQ(Sql(a).counters(), "1,3");
        EXPECT_EQ(Sql(b).counters(), "2");

        meta.exec("DROP TRIGGER fail");
        db.store(id, 0, records);
        EXPECT_EQ(Sql(a).counters(), "1,3");
        EXPECT_EQ(Sql(b).counters(), "2");
        EXPECT_EQ(db.checkpoint(id, 0).counter, 3u);
    }


    TEST_F(SQLiteTest, OriginalCrcFollowsReplacementAndCheckpointAcrossRestart)
    {
        const auto records = snapshot({{.message = "plain"}, {.pid = maximum}, {.time_base = maximum}});
        const auto crc = records.back().crc();
        {
            SQLiteDatabase db(directory);
            db.store(id, 0, records);
            db.store(id, 0, records);
            EXPECT_EQ(db.maximum_counter(id), 3u);
            EXPECT_EQ(db.maximum_counter(other), 0u);
            for (const auto record : records)
                EXPECT_EQ(db.event_crc(id, record.counter()), record.crc());
        }
        SQLiteDatabase reopened(directory);
        EXPECT_EQ(reopened.checkpoint(id, 0), (Checkpoint{3, crc}));
        EXPECT_EQ(Sql(a).integer("SELECT record_crc FROM events WHERE counter=1"), records.front().crc());
        EXPECT_EQ(Sql(a).integer("SELECT record_crc FROM events WHERE counter=2 AND severity=0"),
                  (*std::next(records.begin())).crc());
        const auto file = directory / Sql(a).scalar(
            "SELECT date(received_ns/1000000000,'unixepoch')||'.db' FROM events LIMIT 1");
        EXPECT_EQ(Sql(file).integer("SELECT record_crc FROM events WHERE counter=3 AND severity=0"), crc);
        EXPECT_EQ(Sql(file).counters(), "3");
        Sql(file).exec("UPDATE events SET record_crc=(record_crc+1)%4294967296");
        EXPECT_THROW(reopened.store(id, 0, records), ConsistencyError);
        Sql(file).exec(("UPDATE events SET record_crc=" + std::to_string(crc)).c_str());
        EXPECT_THROW(reopened.store(id, 0, snapshot({{.time_base = maximum, .message = "different"}}, 2)),
                     ConsistencyError);
        EXPECT_EQ(reopened.checkpoint(id, 0), (Checkpoint{3, crc}));
    }

    TEST_F(SQLiteTest, LocalCollisionsCannotPublishCheckpoint)
    {
        SQLiteDatabase db(directory);
        db.store(id, 1, snapshot({{.message = "original"}}));
        const auto saved = db.checkpoint(id, 1);
        EXPECT_THROW(db.store(id, 1, snapshot({{.message = "conflict"}, {}})), ConsistencyError);
        EXPECT_THROW(db.store(id, 2, snapshot({{.message = "other ring"}})), ConsistencyError);
        EXPECT_THROW(db.store(id, 2, snapshot({{.pid = maximum}})), ConsistencyError);
        EXPECT_EQ(db.checkpoint(id, 1), saved);
        EXPECT_EQ(db.checkpoint(id, 2), Checkpoint{});
        EXPECT_EQ(Sql(a).scalar("SELECT message FROM events"), "original");
        EXPECT_FALSE(fs::exists(b));
        EXPECT_EQ(db.maximum_counter(id), 1u);
        Sql(a).exec("UPDATE events SET record_crc=record_crc+1");
        EXPECT_THROW(db.store(id, 1, snapshot({{.message = "original"}})), ConsistencyError);
        EXPECT_EQ(db.checkpoint(id, 1), saved);
    }

    TEST_F(SQLiteTest, MetadataLockRollsBackPartitionEventsAndCatalogTogether)
    {
        SQLiteDatabase db(directory, {.max_open_databases = 1});
        Sql meta(metadata);
        meta.exec("CREATE TRIGGER reject BEFORE INSERT ON reception_routed "
                  "BEGIN SELECT RAISE(ABORT,'unexpected routing'); END");
        const auto records = snapshot({{}, {.time_base = day, .tid = maximum}, {}});
        // The first eviction must commit its daily rows and range together.
        meta.exec("BEGIN IMMEDIATE");
        EXPECT_THROW(db.store(id, 1, records), DatabaseError);
        EXPECT_EQ(Sql(a).counters(), "");
        EXPECT_FALSE(fs::exists(b));
        EXPECT_EQ(db.checkpoint(id, 1), Checkpoint{});
        meta.exec("ROLLBACK");
        EXPECT_EQ(db.maximum_counter(id), 0u);
        EXPECT_EQ(meta.integer("SELECT count(*) FROM partition_catalog"), 0);
        db.store(id, 1, records);
        EXPECT_EQ(Sql(a).counters(), "1,3");
        EXPECT_EQ(Sql(b).counters(), "2");
        EXPECT_EQ(db.maximum_counter(id), 3u);
        EXPECT_EQ(db.checkpoint(id, 1), (Checkpoint{3, records.back().crc()}));
        EXPECT_EQ(meta.integer("SELECT count(*) FROM reception_routed"), 0);
    }

    TEST_F(SQLiteTest, ReceptionClaimsSurviveEvictionAndRollbackOfLaterDays)
    {
        SQLiteDatabase db(directory, {.max_open_databases = 1});
        const auto records = snapshot({{.time_base = maximum}, {}, {.monotonic_ns = maximum},
                                       {.time_base = 2 * day}});
        ASSERT_TRUE(fs::create_directory(c));
        EXPECT_THROW(db.store(id, 1, records), DatabaseError);
        EXPECT_EQ(db.checkpoint(id, 1), Checkpoint{});
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM reception_routed"), 2);
        EXPECT_EQ(db.maximum_counter(id), 3u);
        ASSERT_TRUE(fs::remove(c));
        db.store(id, 1, records);
        EXPECT_EQ(db.checkpoint(id, 1), (Checkpoint{4, records.back().crc()}));
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM reception_routed"), 2);
        EXPECT_EQ(db.event_crc(id, 1), records.front().crc());
    }

    TEST_F(SQLiteTest, CatalogExtendsOverlappingRangesOncePerPartitionTransaction)
    {
        SQLiteDatabase db(directory);
        Sql meta(metadata);
        meta.exec("CREATE TABLE changes(partition_id INTEGER);"
                  "CREATE TRIGGER added AFTER INSERT ON partition_catalog "
                  "BEGIN INSERT INTO changes VALUES(new.partition_id); END;"
                  "CREATE TRIGGER extended AFTER UPDATE ON partition_catalog "
                  "BEGIN INSERT INTO changes VALUES(new.partition_id); END");
        auto batch = snapshot({{.time_base = day}, {}, {.time_base = day}, {}, {.time_base = day}}, 10);
        db.store(id, 1, batch);
        EXPECT_EQ(meta.integer("SELECT count(*) FROM changes"), 2);
        EXPECT_EQ(meta.integer("SELECT count(*) FROM partition_catalog WHERE partition_id=0 "
                               "AND min_counter=12 AND max_counter=14"), 1);
        EXPECT_EQ(meta.integer("SELECT count(*) FROM partition_catalog WHERE partition_id=86400000000000 "
                               "AND min_counter=11 AND max_counter=15"), 1);
        for (const auto record : batch)
            EXPECT_EQ(db.event_crc(id, record.counter()), record.crc());

        // Another ring contributes an older counter, then a newer counter
        // with an earlier event timestamp. Gaps remain exact lookup misses.
        db.store(id, 2, snapshot({{}}, 4));
        db.store(id, 2, snapshot({{}}, 19));
        EXPECT_EQ(meta.integer("SELECT count(*) FROM changes"), 4);
        EXPECT_EQ(meta.integer("SELECT min_counter FROM partition_catalog WHERE partition_id=0"), 5);
        EXPECT_EQ(meta.integer("SELECT max_counter FROM partition_catalog WHERE partition_id=0"), 20);
        EXPECT_FALSE(db.event_crc(id, 7));
        EXPECT_EQ(db.maximum_counter(id), 20u);
        db.store(other, 1, snapshot({{}}, 199));
        EXPECT_EQ(meta.integer("SELECT count(*) FROM partition_catalog"), 3);
        EXPECT_EQ(db.maximum_counter(id), 20u);
        EXPECT_EQ(db.maximum_counter(other), 200u);
        EXPECT_FALSE(db.event_crc(other, 20));
    }

    TEST_F(SQLiteTest, MaximumAndExactLookupsDoNotOpenNonCandidates)
    {
        std::uint32_t crc{};
        {
            SQLiteDatabase db(directory);
            const auto records = snapshot({{}, {.time_base = day}});
            crc = records.front().crc();
            db.store(id, 1, records);
            db.store(other, 1, snapshot({{.time_base = day}}));
        }
        ASSERT_TRUE(fs::remove(b));
        SQLiteDatabase reopened(directory);
        EXPECT_EQ(reopened.maximum_counter(id), 2u);
        EXPECT_EQ(reopened.maximum_counter(other), 1u);
        EXPECT_EQ(reopened.event_crc(id, 1), crc);
        EXPECT_FALSE(reopened.event_crc(id, 3));
        EXPECT_THROW(static_cast<void>(reopened.event_crc(id, 2)), DatabaseError);
        EXPECT_THROW(static_cast<void>(reopened.event_crc(other, 1)), DatabaseError);
        EXPECT_FALSE(fs::exists(b));
    }

    TEST_F(SQLiteTest, CatalogPublicationFailureRollsBackAndForgetsPendingRanges)
    {
        SQLiteDatabase db(directory);
        Sql meta(metadata);
        db.store(id, 0, snapshot({{}}, 9));
        const auto saved = db.checkpoint(id, 0);
        meta.exec("CREATE TRIGGER block BEFORE UPDATE ON partition_catalog "
                  "BEGIN SELECT RAISE(ABORT, 'catalog unavailable'); END");
        EXPECT_THROW(db.store(id, 1, snapshot({{}, {}}, 50)), DatabaseError);
        EXPECT_EQ(db.checkpoint(id, 0), saved);
        EXPECT_EQ(db.checkpoint(id, 1), Checkpoint{});
        EXPECT_EQ(Sql(a).counters(), "10");
        EXPECT_EQ(db.maximum_counter(id), 10u);
        meta.exec("DROP TRIGGER block");
        db.store(id, 1, snapshot({{}}, 12));
        EXPECT_EQ(Sql(a).counters(), "10,13");
        EXPECT_EQ(meta.integer("SELECT min_counter FROM partition_catalog"), 10);
        EXPECT_EQ(meta.integer("SELECT max_counter FROM partition_catalog"), 13);
    }

    TEST_F(SQLiteTest, MissingOrDamagedCatalogRebuildsFromAllStoredPartitionsAndUuids)
    {
        const auto records = snapshot({{}, {.time_base = day}, {}, {.time_base = 2 * day}});
        const auto crc = records.front().crc();
        Checkpoint saved;
        {
            SQLiteDatabase db(directory);
            db.store(id, 0, records);
            saved = db.checkpoint(id, 0);
            db.store(other, 2, snapshot({{.time_base = day}}, 90));
        }
        for (auto damage : {"DROP TABLE partition_catalog", "DELETE FROM partition_catalog",
                            "DROP TABLE partition_catalog; CREATE TABLE partition_catalog(partition_id INTEGER)",
                            "DELETE FROM partition_catalog WHERE partition_id=86400000000000",
                            "UPDATE partition_catalog SET max_counter=26 WHERE partition_id=0",
                            "UPDATE partition_catalog SET min_counter=-1",
                            "UPDATE partition_catalog SET time_from=time_from+1",
                            "UPDATE partition_catalog SET time_to=time_to+1",
                            "UPDATE partition_catalog SET time_to=NULL",
                            "UPDATE partition_catalog SET time_to=time_from",
                            "UPDATE partition_catalog SET partition_id=partition_id+1",
                            "DELETE FROM catalog_state", "DROP TABLE catalog_state"}) {
            SCOPED_TRACE(damage);
            Sql(metadata).exec(damage);
            SQLiteDatabase db(directory);
            EXPECT_EQ(db.maximum_counter(id), 4u);
            EXPECT_EQ(db.maximum_counter(other), 91u);
            EXPECT_EQ(db.event_crc(id, 1), crc);
            EXPECT_EQ(db.event_crc(id, 4), saved.record_crc);
            EXPECT_EQ(db.checkpoint(id, 0), saved);
            EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM partition_catalog"), 4);
            EXPECT_EQ(Sql(metadata).integer("SELECT min_counter FROM partition_catalog WHERE partition_id=0"), 1);
            EXPECT_EQ(Sql(metadata).integer("SELECT max_counter FROM partition_catalog WHERE partition_id=0"), 3);
            EXPECT_EQ(Sql(metadata).integer("SELECT time_to FROM partition_catalog WHERE time_from=0"), day);
        }
        ASSERT_TRUE(fs::remove(metadata));
        SQLiteDatabase rebuilt(directory);
        EXPECT_EQ(rebuilt.maximum_counter(id), 4u);
        EXPECT_EQ(rebuilt.maximum_counter(other), 91u);
        EXPECT_EQ(rebuilt.event_crc(id, 1), crc);
        EXPECT_EQ(rebuilt.checkpoint(id, 0), Checkpoint{});
    }

    TEST_F(SQLiteTest, MissingCatalogRebuildFailureCannotMasqueradeAsEmptyStorage)
    {
        {
            SQLiteDatabase db(directory);
            db.store(id, 0, snapshot({{}}));
        }
        Sql(metadata).exec("DROP TABLE partition_catalog");
        ASSERT_TRUE(std::ofstream(b));
        EXPECT_THROW((SQLiteDatabase{directory}), DatabaseError);
        ASSERT_TRUE(std::ofstream(b) << "damaged");
        EXPECT_THROW((SQLiteDatabase{directory}), DatabaseError);
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM sqlite_schema WHERE name='partition_catalog'"), 0);
        ASSERT_TRUE(fs::remove(b));
        SQLiteDatabase restored(directory);
        EXPECT_EQ(restored.maximum_counter(id), 1u);
        EXPECT_EQ(restored.checkpoint(id, 0).counter, 1u);
    }

    TEST_F(SQLiteTest, MixedReceptionAndOrdinaryTransactionsPublishIndependentCatalogRows)
    {
        SQLiteDatabase db(directory);
        const auto records = snapshot({{.time_base = maximum}, {}, {.monotonic_ns = maximum},
                                       {.time_base = day}, {.time_base = maximum}, {}});
        db.store(id, 0, records);
        db.store(id, 0, records);
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM reception_routed"), 3);
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM partition_catalog"), 3);
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM partition_catalog WHERE min_counter=1 AND max_counter=5"), 1);
        EXPECT_EQ(db.maximum_counter(id), 6u);
        for (const auto record : records)
            EXPECT_EQ(db.event_crc(id, record.counter()), record.crc());
        Sql(metadata).exec("DELETE FROM partition_catalog");
        EXPECT_EQ(db.maximum_counter(id), 6u);
        EXPECT_EQ(db.event_crc(id, 1), records.front().crc());
        EXPECT_EQ(Sql(metadata).integer("SELECT count(*) FROM reception_routed"), 3);
    }

    TEST_F(SQLiteTest, ReceptionClaimFailureRollsBackItsCatalogAndPartitionRows)
    {
        SQLiteDatabase db(directory);
        Sql meta(metadata);
        meta.exec("CREATE TRIGGER fail BEFORE INSERT ON reception_routed "
                  "BEGIN SELECT RAISE(ABORT,'claim failed'); END");
        const auto records = snapshot({{.time_base = maximum}});
        EXPECT_THROW(db.store(id, 0, records), DatabaseError);
        EXPECT_EQ(db.maximum_counter(id), 0u);
        EXPECT_EQ(db.checkpoint(id, 0), Checkpoint{});
        EXPECT_EQ(meta.integer("SELECT count(*) FROM partition_catalog"), 0);
        EXPECT_EQ(meta.integer("SELECT count(*) FROM reception_routed"), 0);
        db.rebuild_catalog();
        EXPECT_EQ(db.maximum_counter(id), 0u);
        meta.exec("DROP TRIGGER fail");
        db.store(id, 0, records);
        EXPECT_EQ(db.maximum_counter(id), 1u);
        EXPECT_EQ(db.event_crc(id, 1), records.front().crc());
    }

    TEST_F(SQLiteTest, HealthyCatalogSkipsUnrelatedFilesEvenOnReopen)
    {
        SQLiteDatabase db(directory);
        ASSERT_TRUE(std::ofstream(b) << "not a database");
        const auto records = snapshot({{.message = "ordinary"}, {.pid = maximum}});
        db.store(id, 0, records);
        db.store(id, 0, records);
        EXPECT_EQ(db.checkpoint(id, 0), (Checkpoint{2, records.back().crc()}));
        EXPECT_EQ(Sql(a).counters(), "1,2");
        SQLiteDatabase reopened(directory);
        EXPECT_EQ(reopened.event_crc(id, 1), records.front().crc());
        EXPECT_EQ(reopened.maximum_counter(id), 2u);
        // An explicit rebuild must inspect all files and cannot publish
        // partial results when one of them cannot be read.
        EXPECT_THROW(reopened.rebuild_catalog(), DatabaseError);
        EXPECT_EQ(reopened.maximum_counter(id), 2u);
        EXPECT_EQ(reopened.event_crc(id, 2), records.back().crc());
    }

    TEST_F(SQLiteTest, RecoverySearchChecksAllCandidateFilesForTheRequestedIdentity)
    {
        SQLiteDatabase db(directory);
        db.store(id, 0, snapshot({{.message = "original"}}));
        db.store(other, 0, snapshot({{.time_base = day}}));
        const auto saved = db.checkpoint(id, 0);
        EXPECT_EQ(db.event_crc(id, 1), saved.record_crc);
        EXPECT_EQ(db.event_crc(other, 1), db.checkpoint(other, 0).record_crc);
        EXPECT_FALSE(db.event_crc(id, 2));
        EXPECT_THROW(static_cast<void>(db.event_crc(id, maximum)), std::overflow_error);

        // The local keys allow a different day for the same identity. Both
        // ranges must be inspected, including after reopening the catalog.
        db.store(id, 2, snapshot({{.time_base = day}}));
        EXPECT_THROW(static_cast<void>(db.event_crc(id, 1)), ConsistencyError);
        SQLiteDatabase reopened(directory);
        EXPECT_THROW(static_cast<void>(reopened.event_crc(id, 1)), ConsistencyError);
        EXPECT_EQ(db.event_crc(other, 1), db.checkpoint(other, 0).record_crc);
        EXPECT_EQ(db.maximum_counter(other), 1u);
        Sql(b).exec(("UPDATE events SET record_crc=" + std::to_string(saved.record_crc)).c_str());
        EXPECT_EQ(db.event_crc(id, 1), saved.record_crc);
        Sql(b).exec("UPDATE events SET record_crc=-1");
        EXPECT_THROW(static_cast<void>(db.event_crc(id, 1)), ConsistencyError);
    }

    TEST_F(SQLiteTest, ReconnectDetectsDifferentDayCollisionBeforeRetryingPartialCommit)
    {
        const auto path = root / "events.lw";
        constexpr std::array<std::uint64_t, 2> sizes{8192, 4096};
        Storage storage(path, sizes);
        const auto uuid = storage.lock()->metadata()->storage_uuid;
        ASSERT_TRUE(storage.lock()->write(1, {.time_base = day, .message = "live"}));
        SQLiteDatabase db(directory);
        Sql meta(metadata);
        meta.exec("CREATE TRIGGER fail BEFORE INSERT ON checkpoints BEGIN SELECT RAISE(ABORT,'test'); END");
        EXPECT_THROW(db.store(uuid, 1, snapshot({{.message = "previous history"}})), DatabaseError);
        meta.exec("DROP TRIGGER fail");
        const auto global = storage.lock()->counter();
        ASSERT_EQ(global, db.maximum_counter(uuid));
        EXPECT_THROW((Collector{storage, db}), ConsistencyError);
        EXPECT_THROW((Collector{storage, db}), ConsistencyError);
        EXPECT_EQ(db.checkpoint(uuid, 1), Checkpoint{});
        EXPECT_FALSE(fs::exists(b));
        EXPECT_EQ(Sql(a).scalar("SELECT message FROM events"), "previous history");
        EXPECT_EQ(storage.lock()->buffer(1)->first()->record.message(), "live");
        const auto access = storage.lock();
        const auto diagnostic = access->buffer(0)->last();
        ASSERT_TRUE(diagnostic);
        EXPECT_EQ(diagnostic->record.severity(), Severity::system);
        EXPECT_NE(diagnostic->record.message().find("event identity collision"), std::string_view::npos);
    }

    TEST_F(SQLiteTest, ActualMaximumIncludesPartialCommitsAndIgnoresOtherStorage)
    {
        SQLiteDatabase db(directory);
        db.store(other, 0, snapshot({{.time_base = day}}, 100));
        db.store(id, 2, snapshot({{}}));
        const auto saved = db.checkpoint(id, 2);
        Sql meta(metadata);
        meta.exec("CREATE TRIGGER fail BEFORE UPDATE ON checkpoints BEGIN SELECT RAISE(ABORT,'fail'); END");
        const auto records = snapshot({{.time_base = 2 * day}, {.time_base = day}}, 1);
        EXPECT_THROW(db.store(id, 2, records), DatabaseError);
        EXPECT_EQ(db.checkpoint(id, 2), saved);
        EXPECT_EQ(db.maximum_counter(id), 3u);
        EXPECT_EQ(db.maximum_counter(other), 101u);
        {
            SQLiteDatabase reopened(directory);
            EXPECT_EQ(reopened.maximum_counter(id), 3u);
            EXPECT_EQ(reopened.checkpoint(id, 2), saved);
            EXPECT_EQ(reopened.event_crc(id, 3), records.back().crc());
        }
        meta.exec("DROP TRIGGER fail");
        db.store(id, 2, records);
        EXPECT_EQ(db.checkpoint(id, 2), (Checkpoint{3, records.back().crc()}));
        EXPECT_EQ(Sql(b).counters(), "3,101");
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
        EXPECT_EQ(db.checkpoint(id, 0).counter, 1u);
        file.exec("DROP INDEX unique_message");
        db.store(id, 0, records);
        EXPECT_EQ(file.counters(), "1,2,3");
        EXPECT_EQ(db.checkpoint(id, 0).counter, 3u);
    }


    TEST_F(SQLiteTest, RestoredStorageCannotReuseAnIdentityFromAPartiallyCommittedSnapshot)
    {
        const auto path = root / "events.lw";
        const auto backup = root / "backup.lw";
        constexpr std::array<std::uint64_t, 2> sizes{8192, 4096};
        Uuid uuid;
        {
            Storage storage(path, sizes);
            uuid = storage.lock()->metadata()->storage_uuid;
        }
        fs::copy_file(path, backup);
        {
            Storage storage(path);
            SQLiteDatabase db(directory);
            Collector collector(storage, db);
            ASSERT_TRUE(storage.lock()->write(1, {.message = "committed"}));
            collector.collect_once();
            ASSERT_TRUE(storage.lock()->write(1, {.time_base = day, .message = "partial"}));
            Sql meta(metadata);
            meta.exec("CREATE TRIGGER fail BEFORE UPDATE ON checkpoints BEGIN SELECT RAISE(ABORT,'test'); END");
            EXPECT_THROW(collector.collect_once(), DatabaseError);
            EXPECT_EQ(db.checkpoint(uuid, 1).counter, 1u);
            EXPECT_EQ(db.maximum_counter(uuid), 2u);
            meta.exec("DROP TRIGGER fail");
        }
        fs::copy_file(backup, path, fs::copy_options::overwrite_existing);
        Storage restored(path);
        SQLiteDatabase reopened(directory);
        Collector collector(restored, reopened);
        ASSERT_EQ(restored.lock()->validate(), RingError::none);
        EXPECT_EQ(restored.lock()->write(1, {.message = "next"}).counter, 4u);
        collector.collect_once();
        EXPECT_EQ(reopened.checkpoint(uuid, 1).counter, 4u);
        EXPECT_EQ(Sql(a).counters(), "1,4");
        EXPECT_EQ(Sql(b).counters(), "2");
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
            EXPECT_EQ(db.checkpoint(uuid, 0).counter, 1u);
            EXPECT_EQ(db.checkpoint(uuid, 1).counter, 2u);
        }
        ASSERT_TRUE(storage.lock()->write(0, {}));
        SQLiteDatabase reopened(directory);
        Collector resumed(storage, reopened);
        resumed.collect_once();
        EXPECT_EQ(reopened.checkpoint(uuid, 0).counter, 3u);
        EXPECT_EQ(reopened.checkpoint(uuid, 1).counter, 2u);
        EXPECT_EQ(Sql(a).counters(), "2,3");
        EXPECT_EQ(Sql(b).counters(), "1");
    }

} // namespace logweaver::impl::daemon
