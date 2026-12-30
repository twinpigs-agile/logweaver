// File: tests/daemon/test_sqlitedatabase.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "sql.hpp"
#include "../../src/daemon/sqlitedatabase.hpp"
#include "../../src/daemon/sqliteretention.hpp"
#include "../../src/daemon/collector.hpp"
#include "../../src/platform/clock.hpp"
#include "../ringbuffer/storage_fixture.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <iterator>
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
            const fs::path path = directory / "logweaver.db";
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


    TEST_F(SQLiteTest, EmptyDatabaseUsesWal)
    {
        SQLiteDatabase db(directory);
        EXPECT_EQ(db.checkpoint(id, 0), Checkpoint{});
        db.store(id, 0, snapshot({}));
        EXPECT_TRUE(fs::exists(path));
        Sql sql(path);
        EXPECT_EQ(sql.scalar("PRAGMA journal_mode"), "wal");
        EXPECT_EQ(sql.integer("SELECT count(*) FROM checkpoints"), 0);
        EXPECT_EQ(sql.scalar("SELECT group_concat(name) FROM "
                             "(SELECT name FROM sqlite_schema WHERE type='table' ORDER BY name)"),
                  "checkpoints,events");
        EXPECT_FALSE(db.event_crc(id, 1));
        EXPECT_EQ(db.maximum_counter(id), 0u);
    }


    TEST_F(SQLiteTest, SingleFilePreservesLateEventsMidnightAndLeapDay)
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
        const auto received = Sql(path).integer("SELECT received_ns FROM events WHERE counter=3");
        EXPECT_GE(received, before);
        EXPECT_LE(received, after);
        EXPECT_EQ(Sql(path).integer("SELECT count(DISTINCT received_ns) FROM events"), 1);
        EXPECT_EQ(Sql(path).integer("SELECT count(*) FROM events WHERE ring=2"), 6);
        EXPECT_EQ(Sql(path).counters(), "1,2,3,4,5,6");
        EXPECT_EQ(Sql(path).integer("SELECT utc_ns FROM events WHERE counter=1"), 4'102'444'800'000'000'000LL);
        EXPECT_EQ(Sql(path).integer("SELECT utc_ns FROM events WHERE counter=2"), day);
        EXPECT_EQ(Sql(path).integer("SELECT utc_ns FROM events WHERE counter=3"), day - 1);
        EXPECT_EQ(Sql(path).integer("SELECT utc_ns FROM events WHERE counter=4"), 951'782'400'000'000'000LL);
        EXPECT_EQ(Sql(path).integer("SELECT utc_ns FROM events WHERE counter=5"), day + 123);
        EXPECT_EQ(Sql(path).scalar("SELECT name FROM pragma_index_info('events_utc_ns')"), "utc_ns");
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
        Sql file(path);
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
        EXPECT_EQ(Sql(path).integer("SELECT count(*) FROM pragma_table_info('checkpoints') "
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
            Sql edge(path);
            EXPECT_EQ(edge.integer("SELECT counter FROM events"), limit);
            EXPECT_EQ(edge.integer("SELECT utc_ns FROM events"), limit);
            EXPECT_EQ(edge.integer("SELECT severity FROM events"), static_cast<int>(Severity::info));
            EXPECT_EQ(Sql(path).integer("SELECT counter FROM checkpoints"), limit);
        }
        SQLiteDatabase reopened(directory);
        reopened.store(id, 0, snapshot({{}}));
        EXPECT_EQ(reopened.checkpoint(id, 0).counter, limit);
    }


    TEST_F(SQLiteTest, InvalidKeysFailBeforeAnyEventOrCheckpointCanCommit)
    {
        SQLiteDatabase db(directory);
        db.store(id, 2, snapshot({{}}));
        const auto records = snapshot({{}, {.time_base = day}, {.time_base = 2 * day}}, limit - 2);
        EXPECT_THROW(db.store(id, 2, records), std::overflow_error);
        EXPECT_THROW(db.store(id, 2, snapshot({{}}, maximum - 1)), std::overflow_error);
        EXPECT_EQ(db.checkpoint(id, 2).counter, 1u);
        EXPECT_EQ(Sql(path).counters(), "1");
        if constexpr (sizeof(std::size_t) == 8) {
            constexpr auto bad_ring = std::numeric_limits<std::size_t>::max();
            EXPECT_THROW(db.store(id, bad_ring, snapshot({{}}, 1)), std::overflow_error);
            EXPECT_THROW(static_cast<void>(db.checkpoint(id, bad_ring)), std::overflow_error);
        }
        Sql(path).exec("UPDATE checkpoints SET counter=-1");
        EXPECT_THROW(static_cast<void>(db.checkpoint(id, 2)), std::runtime_error);
    }


    TEST_F(SQLiteTest, UnrepresentableIdsBecomeOneDiagnosticWithTheOriginalTime)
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
        Sql file(path);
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


    TEST_F(SQLiteTest, InvalidTimeUsesTheSharedReceptionSample)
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
        Sql file(path);
        EXPECT_EQ(file.counters(), "1,2,3,4,5");
        const auto received = file.integer("SELECT received_ns FROM events WHERE counter=5");
        EXPECT_GE(received, before);
        EXPECT_LE(received, after);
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


    TEST_F(SQLiteTest, DiagnosticRollsBackWithOtherRowsAndRetriesOnce)
    {
        SQLiteDatabase db(directory);
        db.store(id, 1, snapshot({{}}));
        Sql file(path);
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
        EXPECT_EQ(Sql(path).integer("SELECT count(*) FROM events WHERE counter=1 AND severity=0 AND ring=1"), 1);
        EXPECT_EQ(Sql(path).scalar("SELECT message FROM events WHERE counter=2"), "normal");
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
        EXPECT_EQ(Sql(path).counters(), "1,1,2,2,3,3");
        EXPECT_EQ(reopened.checkpoint(id, 4).counter, 3u);
        EXPECT_EQ(reopened.checkpoint(other, 4).counter, 3u);
        EXPECT_EQ(reopened.checkpoint(id, 3).counter, 0u);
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
        EXPECT_EQ(Sql(path).integer("SELECT record_crc FROM events WHERE counter=1"), records.front().crc());
        EXPECT_EQ(Sql(path).integer("SELECT record_crc FROM events WHERE counter=2 AND severity=0"),
                  (*std::next(records.begin())).crc());
        EXPECT_EQ(Sql(path).integer("SELECT record_crc FROM events WHERE counter=3 AND severity=0"), crc);
        EXPECT_EQ(Sql(path).counters(), "1,2,3");
        Sql(path).exec("UPDATE events SET record_crc=(record_crc+1)%4294967296 WHERE counter=3");
        EXPECT_THROW(reopened.store(id, 0, records), ConsistencyError);
        Sql(path).exec(("UPDATE events SET record_crc=" + std::to_string(crc) + " WHERE counter=3").c_str());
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
        EXPECT_EQ(Sql(path).scalar("SELECT message FROM events"), "original");
        EXPECT_EQ(db.maximum_counter(id), 1u);
        Sql(path).exec("UPDATE events SET record_crc=record_crc+1");
        EXPECT_THROW(db.store(id, 1, snapshot({{.message = "original"}})), ConsistencyError);
        EXPECT_EQ(db.checkpoint(id, 1), saved);
    }

    TEST_F(SQLiteTest, IdentityIsIndependentOfEventTimestamp)
    {
        SQLiteDatabase db(directory);
        db.store(id, 0, snapshot({{.message = "original"}}));
        db.store(other, 0, snapshot({{.time_base = day}}));
        const auto saved = db.checkpoint(id, 0);
        EXPECT_EQ(db.event_crc(id, 1), saved.record_crc);
        EXPECT_EQ(db.event_crc(other, 1), db.checkpoint(other, 0).record_crc);
        EXPECT_FALSE(db.event_crc(id, 2));
        EXPECT_THROW(static_cast<void>(db.event_crc(id, maximum)), std::overflow_error);
        EXPECT_THROW(db.store(id, 2, snapshot({{.time_base = day}})), ConsistencyError);
        EXPECT_EQ(db.checkpoint(id, 2), Checkpoint{});
        SQLiteDatabase reopened(directory);
        EXPECT_EQ(reopened.event_crc(id, 1), saved.record_crc);
        EXPECT_EQ(reopened.event_crc(other, 1), db.checkpoint(other, 0).record_crc);
        Sql(path).exec("UPDATE events SET record_crc=-1");
        EXPECT_THROW(static_cast<void>(db.event_crc(id, 1)), ConsistencyError);
    }


    TEST_F(SQLiteTest, CheckpointFailureRollsBackSnapshotAndKeepsIndependentCounterFloors)
    {
        SQLiteDatabase db(directory);
        db.store(other, 0, snapshot({{.time_base = day}}, 100));
        db.store(id, 2, snapshot({{}}));
        const auto saved = db.checkpoint(id, 2);
        Sql meta(path);
        meta.exec("CREATE TRIGGER fail BEFORE UPDATE ON checkpoints BEGIN SELECT RAISE(ABORT,'fail'); END");
        const auto records = snapshot({{.time_base = 2 * day}, {.time_base = day}}, 1);
        EXPECT_THROW(db.store(id, 2, records), DatabaseError);
        EXPECT_EQ(db.checkpoint(id, 2), saved);
        EXPECT_EQ(db.maximum_counter(id), 1u);
        EXPECT_EQ(db.maximum_counter(other), 101u);
        {
            SQLiteDatabase reopened(directory);
            EXPECT_EQ(reopened.maximum_counter(id), 1u);
            EXPECT_EQ(reopened.checkpoint(id, 2), saved);
            EXPECT_FALSE(reopened.event_crc(id, 3));
            EXPECT_EQ(meta.counters(), "1,101");
        }
        meta.exec("DROP TRIGGER fail");
        db.store(id, 2, records);
        EXPECT_EQ(db.checkpoint(id, 2), (Checkpoint{3, records.back().crc()}));
        EXPECT_EQ(Sql(path).counters(), "1,2,3,101");
    }

    TEST_F(SQLiteTest, OnlyIdentityConflictsAreIgnored)
    {
        SQLiteDatabase db(directory);
        db.store(id, 0, snapshot({{.message = "first"}}));
        Sql file(path);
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


    TEST_F(SQLiteTest, ReadersSeeEventsAndCheckpointsTogetherAndDoNotBlockWrites)
    {
        SQLiteDatabase db(directory);
        Sql reader(path);
        reader.exec("BEGIN");
        EXPECT_EQ(reader.integer("SELECT count(*) FROM events"), 0);
        const auto batch = snapshot({{}, {.time_base = day}, {.time_base = maximum}});
        db.store(id, 1, batch);
        EXPECT_EQ(reader.integer("SELECT count(*) FROM checkpoints"), 0);
        EXPECT_EQ(reader.integer("SELECT count(*) FROM events"), 0);
        reader.exec("COMMIT");
        EXPECT_EQ(reader.counters(), "1,2,3");
        EXPECT_EQ(reader.integer("SELECT counter FROM checkpoints"), 3);
        EXPECT_EQ(reader.integer("SELECT record_crc FROM checkpoints"), batch.back().crc());

        reader.exec("BEGIN IMMEDIATE");
        const auto next = snapshot({{}}, 3);
        EXPECT_THROW(db.store(id, 1, next), DatabaseError);
        EXPECT_EQ(reader.counters(), "1,2,3");
        reader.exec("ROLLBACK");
        db.store(id, 1, next);
        EXPECT_EQ(reader.counters(), "1,2,3,4");
    }


    TEST_F(SQLiteTest, FailedFirstCheckpointLeavesNoEventsOrDiagnostics)
    {
        SQLiteDatabase db(directory);
        Sql sql(path);
        sql.exec("CREATE TRIGGER fail BEFORE INSERT ON checkpoints BEGIN SELECT RAISE(ABORT,'test'); END");
        const auto batch = snapshot({{.time_base = maximum}, {.time_base = day}});
        EXPECT_THROW(db.store(id, 0, batch), DatabaseError);
        EXPECT_EQ(db.checkpoint(id, 0), Checkpoint{});
        EXPECT_EQ(db.maximum_counter(id), 0u);
        EXPECT_TRUE(sql.counters().empty());
        sql.exec("DROP TRIGGER fail");
        db.store(id, 0, batch);
        db.store(id, 0, batch);
        EXPECT_EQ(sql.counters(), "1,2");
        EXPECT_EQ(db.checkpoint(id, 0), (Checkpoint{2, batch.back().crc()}));
    }


    TEST_F(SQLiteTest, DisabledRetentionAndVeryLongPeriodsKeepAllEvents)
    {
        {
            SQLiteDatabase db(directory);
            db.store(id, 0, snapshot({{}, {.time_base = day}}));
            db.maintain();
            EXPECT_EQ(Sql(path).counters(), "1,2");
        }
        SQLiteDatabase reopened(directory, {.retention_days = maximum});
        reopened.maintain();
        EXPECT_EQ(Sql(path).counters(), "1,2");
    }


    TEST_F(SQLiteTest, RetentionUsesUtcMidnightAndRevisitsLateArrivals)
    {
        SQLiteDatabase db(directory, {.retention_days = 3});
        const auto cutoff = (static_cast<timestamp_t>(now_ns()) / day - 3) * day;
        const auto records = snapshot({{.time_base = cutoff - 1},
                                       {.time_base = cutoff - 1, .monotonic_ns = 1},
                                       {.time_base = cutoff + 1}, {.time_base = limit},
                                       {.time_base = maximum}, {}});
        db.store(id, 0, records);
        EXPECT_EQ(Sql(path).counters(), "1,2,3,4,5,6");
        const auto saved = db.checkpoint(id, 0);
        db.maintain();
        EXPECT_EQ(Sql(path).counters(), "2,3,4,5");
        EXPECT_FALSE(db.event_crc(id, 6));
        EXPECT_EQ(db.maximum_counter(id), 6u);
        EXPECT_EQ(db.checkpoint(id, 0), saved);
        db.store(id, 0, records);
        EXPECT_EQ(Sql(path).counters(), "2,3,4,5");
        db.store(id, 0, snapshot({{.time_base = 42}}, 6));
        EXPECT_EQ(Sql(path).counters(), "2,3,4,5,7");
        db.maintain();
        EXPECT_EQ(Sql(path).counters(), "2,3,4,5");
        EXPECT_EQ(db.checkpoint(id, 0).counter, 7u);
    }


    TEST_F(SQLiteTest, CleanupUsesTimeIndexAndPrimaryKeyAndTakesNoWriterLockWhenIdle)
    {
        SQLiteDatabase db(directory, {.retention_days = 1});
        db.store(id, 0, snapshot({{.time_base = limit}, {.time_base = limit}}));
        Sql sql(path);
        const auto select = sql.plan(retention::select_keys);
        const auto remove = sql.plan(retention::delete_event);
        EXPECT_NE(select.find("SEARCH events USING COVERING INDEX events_utc_ns"), select.npos) << select;
        EXPECT_NE(remove.find("SEARCH events USING PRIMARY KEY"), remove.npos) << remove;
        EXPECT_EQ(select.find("SCAN"), select.npos) << select;
        EXPECT_EQ(select.find("TEMP B-TREE"), select.npos) << select;
        EXPECT_EQ(remove.find("SCAN"), remove.npos) << remove;

        // A competing writer excludes BEGIN IMMEDIATE but permits a WAL reader.
        sql.exec("BEGIN IMMEDIATE");
        EXPECT_FALSE(db.maintain());
        sql.exec("ROLLBACK");
        EXPECT_EQ(sql.counters(), "1,2");
    }


    TEST_F(SQLiteTest, SparseCountersUseIndependentRingCheckpointsAndStorageIdentities)
    {
        SQLiteDatabase db(directory, {.retention_days = 1});
        db.store(id, 1, snapshot({{}}));
        db.store(id, 1, snapshot({{}}, 1000000));
        db.store(other, 1, snapshot({{.time_base = limit}}, 1000000));
        const auto saved = db.checkpoint(id, 1);
        EXPECT_FALSE(db.maintain());
        EXPECT_FALSE(db.event_crc(id, 1));
        EXPECT_FALSE(db.event_crc(id, 1000001));
        EXPECT_TRUE(db.event_crc(other, 1000001));
        EXPECT_EQ(db.maximum_counter(id), 1000001u);

        // The same ring's older snapshot is a retry. A different ring may
        // still have unread records below the storage-wide counter floor.
        db.store(id, 1, snapshot({{}}));
        db.store(id, 2, snapshot({{.time_base = limit}}, 41));
        EXPECT_EQ(db.checkpoint(id, 1), saved);
        EXPECT_EQ(db.checkpoint(id, 2).counter, 42u);
        EXPECT_EQ(Sql(path).counters(), "42,1000001");
    }


    TEST_F(SQLiteTest, RetryChecksSurvivingRowsAndInsertsOnlyTheUncommittedSuffix)
    {
        Checkpoint saved;
        {
            SQLiteDatabase db(directory, {.retention_days = 1});
            db.store(id, 0, snapshot({{}, {.time_base = limit}, {}}));
            saved = db.checkpoint(id, 0);
            db.maintain();
        }
        SQLiteDatabase db(directory);
        EXPECT_EQ(Sql(path).counters(), "2");
        EXPECT_THROW(db.store(id, 0, snapshot({{}, {.message = "different"}})), ConsistencyError);
        EXPECT_EQ(db.checkpoint(id, 0), saved);
        db.store(id, 0, snapshot({{}, {.time_base = limit}}));
        EXPECT_EQ(db.checkpoint(id, 0), saved);
        EXPECT_EQ(Sql(path).counters(), "2");
        db.store(id, 0, snapshot({{}, {.time_base = limit}, {}, {.message = "new"}}));
        EXPECT_EQ(db.checkpoint(id, 0).counter, 4u);
        EXPECT_EQ(Sql(path).counters(), "2,4");
    }


    TEST_F(SQLiteTest, DurableFloorIncludesSurvivingEventsAndAllCheckpoints)
    {
        SQLiteDatabase db(directory);
        db.store(id, 0, snapshot({{}}, 7));
        db.store(id, 1, snapshot({{}}, 14));
        db.store(other, 0, snapshot({{}}, 99));
        Sql sql(path);
        sql.exec("DELETE FROM checkpoints WHERE counter=15");
        EXPECT_EQ(db.maximum_counter(id), 15u);
        sql.exec("DELETE FROM events");
        EXPECT_EQ(db.maximum_counter(id), 8u);
        EXPECT_EQ(db.maximum_counter(other), 100u);
    }


    TEST_F(SQLiteTest, CompleteExpirationSurvivesRestartAndRejectsCheckpointCollision)
    {
        const auto records = snapshot({{}, {}}, limit - 2);
        const Checkpoint saved{limit, records.back().crc()};
        {
            SQLiteDatabase db(directory, {.retention_days = 1});
            db.store(id, 0, records);
            db.maintain();
            EXPECT_TRUE(Sql(path).counters().empty());
        }
        SQLiteDatabase reopened(directory);
        EXPECT_EQ(reopened.maximum_counter(id), limit);
        EXPECT_EQ(reopened.maximum_counter(other), 0u);
        EXPECT_EQ(reopened.checkpoint(id, 0), saved);
        reopened.store(id, 0, records);
        EXPECT_THROW(reopened.store(id, 0, snapshot({{.message = "collision"}}, limit - 1)), ConsistencyError);
        EXPECT_EQ(reopened.checkpoint(id, 0), saved);
        EXPECT_TRUE(Sql(path).counters().empty());
    }


    TEST_F(SQLiteTest, CleanupCommitsAtMostFiveThousandAtATimeAndCollectionCanResume)
    {
        SQLiteDatabase db(directory, {.retention_days = 1});
        // The highest counters have the oldest timestamps.
        db.store(id, 0, snapshot({{.time_base = 10003}}));
        Sql sql(path);
        sql.exec(R"(
            WITH RECURSIVE seq(n) AS (VALUES(2) UNION ALL SELECT n+1 FROM seq WHERE n<10003)
            INSERT INTO events(storage_id, counter, record_crc, ring, received_ns, time_base, monotonic_ns,
                               utc_ns, hostname, process, pid, tid, severity, tag, message, format, blob)
            SELECT storage_id, n, 0, 0, 0, 10004-n, 0, 10004-n, '', '', 0, 0, 1, '', '', '', X''
            FROM events, seq WHERE counter=1;
            UPDATE checkpoints SET counter=10003, record_crc=0;
            CREATE TRIGGER interrupt BEFORE DELETE ON events WHEN OLD.counter=5002
            BEGIN SELECT RAISE(ABORT, 'interrupted'); END;
        )");
        EXPECT_TRUE(db.maintain());
        EXPECT_THROW(db.maintain(), DatabaseError);
        EXPECT_EQ(sql.integer("SELECT count(*) FROM events"), 5003);
        EXPECT_EQ(sql.integer("SELECT max(counter) FROM events"), 5003);
        EXPECT_FALSE(db.event_crc(id, 5004));
        EXPECT_TRUE(db.event_crc(id, 5003));
        EXPECT_EQ(db.maximum_counter(id), 10003u);
        sql.exec("DROP TRIGGER interrupt");
        SQLiteDatabase resumed(directory, {.retention_days = 1});
        resumed.store(id, 0, snapshot({{.time_base = limit}}, 10003));
        EXPECT_TRUE(resumed.maintain());
        EXPECT_EQ(sql.integer("SELECT count(*) FROM events"), 4);
        resumed.store(id, 0, snapshot({{.time_base = limit}}, 10004));
        EXPECT_FALSE(resumed.maintain());
        EXPECT_EQ(sql.counters(), "10004,10005");
        EXPECT_EQ(resumed.checkpoint(id, 0).counter, 10005u);
        EXPECT_GT(sql.integer("PRAGMA freelist_count"), 0);
    }


    TEST_F(SQLiteTest, RestoredStorageCannotReuseExpiredCounters)
    {
        const auto live = root / "events.lw";
        const auto backup = root / "backup.lw";
        constexpr std::array<std::uint64_t, 2> sizes{8192, 4096};
        Uuid uuid;
        {
            Storage storage(live, sizes);
            uuid = storage.lock()->metadata()->storage_uuid;
            ASSERT_TRUE(storage.lock()->write(1, {.message = "before"}));
        }
        fs::copy_file(live, backup);
        {
            Storage storage(live);
            SQLiteDatabase db(directory, {.retention_days = 1});
            ASSERT_TRUE(storage.lock()->write(1, {.message = "after"}));
            Collector(storage, db).collect_once();
            db.maintain();
            EXPECT_TRUE(Sql(path).counters().empty());
            EXPECT_EQ(db.maximum_counter(uuid), 2u);
            EXPECT_EQ(db.checkpoint(uuid, 1).counter, 2u);
            Collector(storage, db).collect_once();
            EXPECT_TRUE(Sql(path).counters().empty());
        }
        fs::copy_file(backup, live, fs::copy_options::overwrite_existing);
        Storage restored(live);
        SQLiteDatabase reopened(directory);
        Collector collector(restored, reopened);
        EXPECT_EQ(restored.lock()->validate(), RingError::none);
        EXPECT_EQ(restored.lock()->buffer(0)->last()->record.severity(), Severity::system);
        EXPECT_EQ(restored.lock()->write(1, {.message = "next"}).counter, 4u);
        collector.collect_once();
        EXPECT_EQ(reopened.checkpoint(uuid, 1).counter, 4u);
        EXPECT_EQ(Sql(path).counters(), "3,4");
    }


    TEST_F(SQLiteTest, ExpiredCheckpointStillProtectsLiveCrc)
    {
        constexpr std::array<std::uint64_t, 2> sizes{8192, 4096};
        Storage storage(root / "events.lw", sizes);
        const auto uuid = storage.lock()->metadata()->storage_uuid;
        ASSERT_TRUE(storage.lock()->write(1, {.message = "live"}));
        SQLiteDatabase db(directory, {.retention_days = 1});
        Collector(storage, db).collect_once();
        db.maintain();
        ASSERT_FALSE(db.event_crc(uuid, 1));
        Sql(path).exec("UPDATE checkpoints SET record_crc=(record_crc+1)%4294967296");
        EXPECT_THROW((Collector{storage, db}), ConsistencyError);
        EXPECT_NE(storage.lock()->buffer(0)->last()->record.message().find("checkpoint CRC mismatch"),
                  std::string_view::npos);
    }


    TEST_F(SQLiteTest, MissingCommittedRowsAreAcceptedWithoutExpirationMetadata)
    {
        constexpr std::array<std::uint64_t, 2> sizes{8192, 4096};
        Storage storage(root / "events.lw", sizes);
        ASSERT_TRUE(storage.lock()->write(1, {.message = "live"}));
        const auto uuid = storage.lock()->metadata()->storage_uuid;
        {
            SQLiteDatabase db(directory);
            Collector(storage, db).collect_once();
            Sql(path).exec("DELETE FROM events");
        }
        SQLiteDatabase db(directory);
        Collector collector(storage, db);
        collector.collect_once();
        EXPECT_TRUE(Sql(path).counters().empty());
        EXPECT_EQ(db.checkpoint(uuid, 1).counter, 1u);
        ASSERT_TRUE(storage.lock()->write(1, {.message = "new"}));
        collector.collect_once();
        EXPECT_EQ(Sql(path).counters(), "2");
        EXPECT_EQ(db.checkpoint(uuid, 1).counter, 2u);
        EXPECT_EQ(storage.lock()->buffer(0)->count(), 0u);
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
        EXPECT_EQ(Sql(path).counters(), "1,2,3");
    }

} // namespace logweaver::impl::daemon
