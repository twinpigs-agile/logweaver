// File: tests/daemon/test_sqlitedatabase.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "sql.hpp"
#include "../../src/daemon/sqlitedatabase.hpp"
#include "../../src/daemon/sqlitedefinition.hpp"
#include "../../src/daemon/sqliteretention.hpp"
#include "../../src/daemon/collector.hpp"
#include "../../src/platform/clock.hpp"
#include "../ringbuffer/storage_fixture.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <fstream>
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

            static constexpr auto legacy_insert = R"(
                INSERT INTO events(storage_id,counter,record_crc,ring,received_ns,time_base,monotonic_ns,
                                   utc_ns,hostname,process,pid,tid,severity,tag,message,format,blob)
                VALUES(X'0123456789ABCDEFFEDCBA9876543210',10,123,4,1234,100,7,107,
                       'host','app',1,2,3,'tag',CAST(X'610062' AS TEXT),'binary',X'00FF')
                ON CONFLICT(storage_id,counter) DO NOTHING
            )";

            static void legacy_database(const fs::path& directory)
            {
                const auto path = directory / "logweaver.db";
                ASSERT_TRUE(fs::create_directory(directory));
                ASSERT_TRUE(std::ofstream(path).good());
                Sql sql(path);
                sql.exec(R"(
                    CREATE TABLE checkpoints (
                        storage_id BLOB NOT NULL, ring INTEGER NOT NULL, counter INTEGER NOT NULL,
                        record_crc INTEGER NOT NULL, PRIMARY KEY(storage_id,ring)
                    ) STRICT, WITHOUT ROWID;
                    CREATE TABLE events (
                        storage_id BLOB NOT NULL, counter INTEGER NOT NULL, record_crc INTEGER NOT NULL,
                        ring INTEGER NOT NULL, received_ns INTEGER NOT NULL, time_base INTEGER NOT NULL,
                        monotonic_ns INTEGER NOT NULL, utc_ns INTEGER NOT NULL, hostname TEXT NOT NULL,
                        process TEXT NOT NULL, pid INTEGER NOT NULL, tid INTEGER NOT NULL, severity INTEGER NOT NULL,
                        tag TEXT NOT NULL, message TEXT NOT NULL, format TEXT NOT NULL, blob BLOB NOT NULL,
                        PRIMARY KEY(storage_id,counter)
                    ) STRICT, WITHOUT ROWID;
                    CREATE INDEX events_utc_ns ON events(utc_ns);
                )");
                sql.exec(legacy_insert);
                sql.exec("UPDATE events SET counter=9;"
                         "INSERT INTO checkpoints SELECT storage_id,ring,counter,record_crc FROM events");
            }

            static void version_one_database(const fs::path& directory)
            {
                legacy_database(directory);
                Sql sql(directory / "logweaver.db");
                add_version_one_metadata(sql);
            }

            static void add_version_one_metadata(Sql& sql)
            {
                sql.exec(R"(
                    ALTER TABLE events ADD COLUMN batch_id INTEGER NOT NULL DEFAULT 0 CHECK(batch_id>=0);
                    CREATE INDEX events_batch_id ON events(batch_id);
                    CREATE TABLE database_state (
                        id INTEGER PRIMARY KEY CHECK (id = 1),
                        last_batch_id INTEGER NOT NULL CHECK (last_batch_id >= 0)
                    ) STRICT;
                    INSERT INTO database_state VALUES(1,0);
                    CREATE TRIGGER events_require_batch BEFORE INSERT ON events WHEN NEW.batch_id <= 0
                    BEGIN SELECT RAISE(ABORT, 'A positive batch_id is required'); END;
                    PRAGMA user_version=1;
                )");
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
        EXPECT_EQ(db.last_ingestion_id(), 0);
        db.store(id, 0, snapshot({}));
        EXPECT_TRUE(fs::exists(path));
        Sql sql(path);
        EXPECT_EQ(sql.scalar("PRAGMA journal_mode"), "wal");
        EXPECT_EQ(sql.integer("SELECT count(*) FROM checkpoints"), 0);
        EXPECT_EQ(sql.scalar("SELECT group_concat(name) FROM "
                             "(SELECT name FROM sqlite_schema WHERE type='table' ORDER BY name)"),
                  "checkpoints,database_state,events");
        EXPECT_EQ(db.last_ingestion_id(), 0);
        EXPECT_EQ(sql.integer("SELECT last_ingestion_id FROM database_state WHERE id=1"), 0);
        EXPECT_EQ(sql.integer("PRAGMA user_version"), 2);
        EXPECT_EQ(sql.scalar("SELECT name FROM pragma_index_info('events_ingestion_id')"), "ingestion_id");
        EXPECT_FALSE(db.event_crc(id, 1));
        EXPECT_EQ(db.maximum_counter(id), 0u);
    }


    TEST_F(SQLiteTest, IngestionIdsAdvanceOnlyForNewRowsAcrossRetriesAndReopen)
    {
        {
            SQLiteDatabase db(directory);
            const auto first = snapshot({{}, {}, {}});
            db.store(id, 0, first);
            Sql sql(path);
            EXPECT_EQ(db.last_ingestion_id(), 3);
            EXPECT_EQ(db.checkpoint(id, 0), (Checkpoint{3, first.back().crc()}));
            EXPECT_EQ(sql.integer("SELECT count(*) FROM events WHERE ingestion_id=counter"), 3);
            db.store(id, 0, first);
            db.store(id, 2, first);
            db.store(id, 0, snapshot({}));
            EXPECT_EQ(sql.counters(), "1,2,3");
            EXPECT_EQ(db.checkpoint(id, 2).counter, 3u);
            EXPECT_EQ(db.last_ingestion_id(), 3);
            db.store(id, 0, snapshot({{}, {}, {}, {}, {}}));
            EXPECT_EQ(db.last_ingestion_id(), 5);
            EXPECT_EQ(sql.scalar("SELECT group_concat(ingestion_id) FROM "
                                 "(SELECT ingestion_id FROM events ORDER BY counter)"), "1,2,3,4,5");
        }
        SQLiteDatabase reopened(directory);
        EXPECT_EQ(reopened.last_ingestion_id(), 5);
        reopened.store(id, 0, snapshot({{}}, 5));
        EXPECT_EQ(reopened.last_ingestion_id(), 6);
        EXPECT_EQ(Sql(path).integer("SELECT ingestion_id FROM events WHERE counter=6"), 6);
    }


    TEST_F(SQLiteTest, IndependentConnectionsPublishInterleavedSourcesInCommitOrder)
    {
        SQLiteDatabase a(directory);
        SQLiteDatabase b(directory);
        a.store(id, 1, snapshot({{.time_base = 900}}, 90));
        EXPECT_EQ(b.last_ingestion_id(), 1);
        b.store(other, 2, snapshot({{.time_base = 300}, {.time_base = 200}}, 5));
        EXPECT_EQ(a.last_ingestion_id(), 3);
        a.store(id, 3, snapshot({{.time_base = 100}}, 2));
        b.store(other, 2, snapshot({{.time_base = 50}}, 7));
        EXPECT_EQ(a.last_ingestion_id(), 5);
        EXPECT_EQ(b.last_ingestion_id(), 5);
        EXPECT_EQ(a.maximum_counter(id), 91u);
        EXPECT_EQ(b.maximum_counter(other), 8u);

        Sql sql(path);
        EXPECT_EQ(sql.scalar("SELECT group_concat(counter || '/' || ingestion_id) FROM "
                             "(SELECT counter,ingestion_id FROM events ORDER BY ingestion_id)"),
                  "91/1,6/2,7/3,3/4,8/5");
        EXPECT_EQ(sql.scalar("SELECT group_concat(counter) FROM (SELECT counter FROM events "
                             "WHERE ingestion_id>1 AND ingestion_id<=4 ORDER BY ingestion_id)"), "6,7,3");
        const auto plan = sql.plan("SELECT message FROM events WHERE ingestion_id>?1 AND ingestion_id<=?2");
        EXPECT_NE(plan.find("events_ingestion_id"), plan.npos) << plan;
    }


    TEST_F(SQLiteTest, StrictPagesCrossRetentionGapsAndSplitOneSnapshot)
    {
        SQLiteDatabase db(directory, {.retention_days = 1});
        db.store(id, 1, snapshot({{.time_base = limit}, {}, {.time_base = limit - 2},
                                  {.time_base = limit - 1}}, 90));
        db.store(other, 0, snapshot({{.time_base = limit}, {}, {.time_base = limit - 3}}));
        EXPECT_FALSE(db.maintain());
        EXPECT_EQ(db.last_ingestion_id(), 7);
        Sql sql(path);
        constexpr auto forward = "SELECT coalesce(group_concat(ingestion_id), '') FROM ("
                                 "SELECT ingestion_id FROM events WHERE ingestion_id>?1 ORDER BY ingestion_id ASC LIMIT ?2)";
        constexpr auto backward = "SELECT coalesce(group_concat(ingestion_id), '') FROM ("
                                  "SELECT ingestion_id FROM events WHERE ingestion_id<?1 ORDER BY ingestion_id DESC LIMIT ?2)";
        EXPECT_EQ(sql.scalar(forward, {0, 2}), "1,3");
        EXPECT_EQ(sql.scalar(forward, {3, 2}), "4,5");
        EXPECT_EQ(sql.scalar(forward, {5, 2}), "7");
        EXPECT_EQ(sql.scalar(forward, {7, 2}), "");
        EXPECT_EQ(sql.scalar(backward, {8, 2}), "7,5");
        EXPECT_EQ(sql.scalar(backward, {5, 2}), "4,3");
        EXPECT_EQ(sql.scalar(backward, {3, 2}), "1");
        EXPECT_EQ(sql.scalar(backward, {1, 2}), "");
        EXPECT_EQ(sql.scalar("SELECT group_concat(counter) FROM (SELECT counter FROM events ORDER BY ingestion_id)"),
                  "91,93,94,1,3");
        for (const auto* query : {forward, backward}) {
            const auto plan = sql.plan(query);
            EXPECT_NE(plan.find("events_ingestion_id"), plan.npos) << plan;
            EXPECT_EQ(plan.find("TEMP B-TREE"), plan.npos) << plan;
        }
    }


    TEST_F(SQLiteTest, FixedWatermarkExcludesLateArrivalsUntilTheNextInterval)
    {
        SQLiteDatabase db(directory);
        db.store(id, 0, snapshot({{.time_base = 200}, {.time_base = 300}}));
        const auto boundary = db.last_ingestion_id();
        db.store(other, 1, snapshot({{.time_base = 50}, {.time_base = 40}}));
        const auto upper = db.last_ingestion_id();
        db.store(id, 0, snapshot({{.time_base = 10}}, 2));
        Sql sql(path);
        constexpr auto history = "SELECT group_concat(utc_ns) FROM (SELECT utc_ns FROM events "
                                 "WHERE ingestion_id<=?1 ORDER BY ingestion_id)";
        constexpr auto interval = "SELECT group_concat(utc_ns) FROM (SELECT utc_ns FROM events "
                                  "WHERE ingestion_id>?1 AND ingestion_id<=?2 ORDER BY ingestion_id ASC LIMIT ?3)";
        EXPECT_EQ(sql.scalar(history, {boundary}), "200,300");
        EXPECT_EQ(sql.scalar(interval, {boundary, upper, 1}), "50");
        EXPECT_EQ(sql.scalar(interval, {boundary, upper, 3}), "50,40");
        EXPECT_EQ(sql.scalar(interval, {upper, db.last_ingestion_id(), 3}), "10");
        for (const auto* query : {history, interval}) {
            const auto plan = sql.plan(query);
            EXPECT_NE(plan.find("events_ingestion_id"), plan.npos) << plan;
            EXPECT_EQ(plan.find("TEMP B-TREE"), plan.npos) << plan;
        }
    }


    TEST_F(SQLiteTest, IndependentDatabasesCanNumberTheSameEventsDifferently)
    {
        SQLiteDatabase a(directory);
        SQLiteDatabase b(root / "second");
        const auto one = snapshot({{.message = "one"}});
        const auto crc = one.front().crc();
        a.store(id, 1, one);
        b.store(other, 0, snapshot({{.message = "two"}}));
        b.store(id, 1, snapshot({{.message = "one"}}));
        a.store(other, 0, snapshot({{.message = "two"}}));
        EXPECT_EQ(a.event_crc(id, 1), crc);
        EXPECT_EQ(b.event_crc(id, 1), crc);
        EXPECT_EQ(a.event_crc(other, 1), b.event_crc(other, 1));
        constexpr auto order = "SELECT group_concat(message) FROM (SELECT message FROM events ORDER BY ingestion_id)";
        EXPECT_EQ(Sql(path).scalar(order), "one,two");
        EXPECT_EQ(Sql(root / "second" / "logweaver.db").scalar(order), "two,one");
    }


    TEST_F(SQLiteTest, ExpiredEventsNeverReleaseTheirIdentifiers)
    {
        {
            SQLiteDatabase db(directory, {.retention_days = 1});
            db.store(id, 1, snapshot({{}, {}}));
            db.store(id, 1, snapshot({{}}, 2));
            EXPECT_FALSE(db.maintain());
            EXPECT_TRUE(Sql(path).counters().empty());
            EXPECT_EQ(db.last_ingestion_id(), 3);
            db.store(id, 1, snapshot({{}, {}, {}}));
            EXPECT_EQ(db.last_ingestion_id(), 3);
            EXPECT_EQ(db.checkpoint(id, 1).counter, 3u);
        }
        SQLiteDatabase db(directory, {.retention_days = 1});
        EXPECT_EQ(db.last_ingestion_id(), 3);
        db.store(id, 1, snapshot({{}, {.time_base = limit}}, 3));
        EXPECT_FALSE(db.maintain());
        EXPECT_EQ(db.last_ingestion_id(), 5);
        EXPECT_EQ(Sql(path).counters(), "5");
        EXPECT_EQ(Sql(path).integer("SELECT ingestion_id FROM events WHERE counter=5"), 5);
        EXPECT_EQ(Sql(path).integer("SELECT count(*) FROM events WHERE ingestion_id>3 AND ingestion_id<=5"), 1);
    }


    TEST_F(SQLiteTest, WatermarkPublishedOncePerInsertingTransaction)
    {
        SQLiteDatabase db(directory);
        Sql sql(path);
        sql.exec(R"(
            CREATE TABLE publications(previous INTEGER, latest INTEGER);
            CREATE TRIGGER track AFTER UPDATE ON database_state
            BEGIN INSERT INTO publications VALUES(OLD.last_ingestion_id, NEW.last_ingestion_id); END;
        )");
        const auto records = snapshot({{}, {}, {}});
        db.store(id, 0, records);
        db.store(id, 0, records);
        db.store(id, 1, records);
        db.store(id, 1, snapshot({}));
        EXPECT_EQ(db.store(id, 2, snapshot({{.message = "conflict"}})).collisions, 1u);
        EXPECT_EQ(sql.integer("SELECT count(*) FROM publications"), 1);
        EXPECT_EQ(sql.integer("SELECT latest FROM publications WHERE previous=0"), 3);
        db.store(id, 0, snapshot({{}, {}, {}, {}, {}}));
        EXPECT_EQ(sql.integer("SELECT count(*) FROM publications"), 2);
        EXPECT_EQ(sql.integer("SELECT latest FROM publications WHERE previous=3"), 5);
    }


    TEST_F(SQLiteTest, DeclinedWatermarkUpdateRollsBackNewRowsButAllowsDuplicateProgress)
    {
        SQLiteDatabase db(directory);
        const auto first = snapshot({{}, {}});
        db.store(id, 0, first);
        Sql sql(path);
        sql.exec("CREATE TRIGGER decline BEFORE UPDATE ON database_state BEGIN SELECT RAISE(IGNORE); END");
        db.store(id, 1, first);
        EXPECT_EQ(db.checkpoint(id, 1), db.checkpoint(id, 0));
        const auto saved = db.checkpoint(id, 0);
        const auto next = snapshot({{}, {}}, 2);
        EXPECT_THROW(db.store(id, 0, next), DatabaseError);
        EXPECT_EQ(sql.counters(), "1,2");
        EXPECT_EQ(db.last_ingestion_id(), 2);
        EXPECT_EQ(db.checkpoint(id, 0), saved);
        sql.exec("DROP TRIGGER decline");
        db.store(id, 0, next);
        EXPECT_EQ(db.last_ingestion_id(), 4);
        EXPECT_EQ(sql.integer("SELECT count(*) FROM events WHERE ingestion_id IN (3,4)"), 2);
    }


    TEST_F(SQLiteTest, ExhaustionAllowsRetriesAndCheckpointOnlyProgress)
    {
        SQLiteDatabase db(directory);
        Sql sql(path);
        sql.exec("UPDATE database_state SET last_ingestion_id=9223372036854775805");
        EXPECT_THROW(db.store(id, 0, snapshot({{}, {}, {}})), DatabaseError);
        EXPECT_EQ(db.checkpoint(id, 0), Checkpoint{});
        EXPECT_TRUE(sql.counters().empty());
        EXPECT_EQ(db.last_ingestion_id(), std::numeric_limits<ingestion_id_t>::max() - 2);

        const auto records = snapshot({{}, {}});
        db.store(id, 0, records);
        EXPECT_EQ(db.last_ingestion_id(), std::numeric_limits<ingestion_id_t>::max());
        EXPECT_EQ(sql.integer("SELECT ingestion_id FROM events WHERE counter=1"), limit - 1);
        EXPECT_EQ(sql.integer("SELECT ingestion_id FROM events WHERE counter=2"), limit);
        db.store(id, 0, records);
        db.store(id, 1, records);
        EXPECT_EQ(db.checkpoint(id, 1), db.checkpoint(id, 0));
        EXPECT_EQ(db.store(id, 2, snapshot({{.message = "collision"}})).collisions, 1u);
        const auto saved = db.checkpoint(id, 0);
        EXPECT_THROW(db.store(id, 0, snapshot({{}, {}, {}})), DatabaseError);
        EXPECT_EQ(db.checkpoint(id, 0), saved);
        EXPECT_EQ(sql.counters(), "1,2");
        EXPECT_EQ(db.last_ingestion_id(), std::numeric_limits<ingestion_id_t>::max());
    }


    TEST_F(SQLiteTest, LegacyUpgradePreservesRowsAndBlocksUnnumberedWriters)
    {
        legacy_database(directory);
        Sql sql(path);
        {
            SQLiteDatabase db(directory);
            EXPECT_EQ(db.last_ingestion_id(), 1);
            EXPECT_EQ(db.checkpoint(id, 4), (Checkpoint{9, 123}));
            EXPECT_EQ(db.event_crc(id, 9), 123u);
            EXPECT_EQ(sql.integer("SELECT count(*) FROM events WHERE ingestion_id=1 AND counter=9 AND ring=4 "
                                  "AND received_ns=1234 AND time_base=100 AND monotonic_ns=7 AND utc_ns=107 "
                                  "AND hostname='host' AND process='app' AND pid=1 AND tid=2 AND severity=3 "
                                  "AND tag='tag' AND hex(message)='610062' AND format='binary' AND hex(blob)='00FF'"), 1);
            EXPECT_EQ(sql.scalar("SELECT name FROM pragma_index_info('events_utc_ns')"), "utc_ns");
            EXPECT_THROW(sql.exec(legacy_insert), std::runtime_error);
            EXPECT_THROW(sql.exec("INSERT INTO events SELECT storage_id,11,record_crc,ring,received_ns,"
                                  "time_base,monotonic_ns,utc_ns,hostname,process,pid,tid,severity,tag,"
                                  "message,format,blob,0 FROM events"), std::runtime_error);
            db.store(id, 4, snapshot({{}}, 9));
            EXPECT_EQ(db.last_ingestion_id(), 2);
        }
        SQLiteDatabase reopened(directory);
        EXPECT_EQ(reopened.last_ingestion_id(), 2);
        EXPECT_EQ(sql.integer("SELECT ingestion_id FROM events WHERE counter=9"), 1);
        EXPECT_EQ(sql.integer("SELECT ingestion_id FROM events WHERE counter=10"), 2);
        EXPECT_EQ(sql.counters(), "9,10");
    }


    TEST_F(SQLiteTest, HistoricalSequenceUsesLegacyOrderThenOriginalIdentity)
    {
        for (const bool version_one : {false, true}) {
            SCOPED_TRACE(version_one);
            const auto folder = root / (version_one ? "v1" : "v0");
            legacy_database(folder);
            Sql sql(folder / "logweaver.db");
            sql.exec(R"(
                INSERT INTO events
                SELECT CASE WHEN n=12 THEN zeroblob(16) ELSE storage_id END, n, 100+n, ring, 20,
                       time_base,monotonic_ns,utc_ns,hostname,process,pid,tid,severity,tag,message,format,blob
                FROM events CROSS JOIN (SELECT 8 AS n UNION ALL SELECT 7 UNION ALL SELECT 12);
            )");
            if (version_one) {
                add_version_one_metadata(sql);
                sql.exec("UPDATE events SET batch_id=7, received_ns=100-counter WHERE counter<>9;"
                         "UPDATE database_state SET last_batch_id=25");
            }
            sql.exec(R"(
                CREATE TEMP TABLE original AS
                SELECT storage_id,counter,record_crc,ring,received_ns,time_base,monotonic_ns,utc_ns,
                       hostname,process,pid,tid,severity,tag,message,format,blob FROM events;
            )");
            constexpr auto order = "SELECT group_concat(counter) FROM (SELECT counter FROM events ORDER BY ingestion_id)";
            {
                SQLiteDatabase upgraded(folder);
                EXPECT_EQ(sql.integer("PRAGMA user_version"), 2);
                EXPECT_EQ(sql.scalar(order), version_one ? "9,12,7,8" : "12,7,8,9");
                EXPECT_EQ(sql.integer("SELECT count(*) FROM events WHERE ingestion_id BETWEEN 1 AND 4"), 4);
                EXPECT_EQ(sql.integer(R"(
                    SELECT count(*) FROM (SELECT * FROM original EXCEPT
                        SELECT storage_id,counter,record_crc,ring,received_ns,time_base,monotonic_ns,utc_ns,
                               hostname,process,pid,tid,severity,tag,message,format,blob FROM events)
                )"), 0);
                EXPECT_EQ(sql.integer("SELECT count(*) FROM sqlite_schema WHERE sql LIKE '%batch_id%' "
                                      "OR name='events_require_batch'"), 0);
                EXPECT_EQ(upgraded.checkpoint(id, 4), (Checkpoint{9, 123}));
                EXPECT_EQ(upgraded.last_ingestion_id(), 4);
                EXPECT_THROW(sql.exec(legacy_insert), std::runtime_error);
                EXPECT_THROW(sql.exec("UPDATE events SET ingestion_id=1 WHERE ingestion_id=2"), std::runtime_error);
            }
            SQLiteDatabase reopened(folder);
            EXPECT_EQ(sql.scalar(order), version_one ? "9,12,7,8" : "12,7,8,9");
            reopened.store(id, 4, snapshot({{}}, 9));
            EXPECT_EQ(sql.integer("SELECT ingestion_id FROM events WHERE counter=10"), 5);
            EXPECT_EQ(reopened.last_ingestion_id(), 5);
        }
    }


    TEST_F(SQLiteTest, VersionOneRejectsInvalidStateAndRollsBackFailedPublication)
    {
        version_one_database(directory);
        Sql sql(path);
        sql.exec("UPDATE events SET batch_id=4");
        EXPECT_THROW((SQLiteDatabase{directory}), DatabaseError);
        sql.exec("UPDATE database_state SET last_batch_id=6; CREATE INDEX events_ingestion_id ON checkpoints(counter)");
        EXPECT_THROW((SQLiteDatabase{directory}), DatabaseError);
        EXPECT_EQ(sql.integer("PRAGMA user_version"), 1);
        EXPECT_EQ(sql.integer("SELECT batch_id FROM events WHERE counter=9"), 4);
        EXPECT_EQ(sql.integer("SELECT last_batch_id FROM database_state"), 6);
        EXPECT_EQ(sql.integer("SELECT record_crc FROM checkpoints WHERE counter=9"), 123);
        EXPECT_THROW(sql.exec(legacy_insert), std::runtime_error);
        sql.exec("DROP INDEX events_ingestion_id");
        SQLiteDatabase upgraded(directory);
        EXPECT_EQ(upgraded.last_ingestion_id(), 1);
    }


    TEST_F(SQLiteTest, FailedUpgradeRollsBackColumnIndexAndState)
    {
        legacy_database(directory);
        Sql sql(path);
        // Block index creation after the old table has been copied and dropped.
        sql.exec("CREATE INDEX events_ingestion_id ON checkpoints(counter)");
        EXPECT_THROW((SQLiteDatabase{directory}), DatabaseError);
        EXPECT_EQ(sql.integer("PRAGMA user_version"), 0);
        EXPECT_EQ(sql.integer("SELECT count(*) FROM pragma_table_info('events') WHERE name='ingestion_id'"), 0);
        EXPECT_EQ(sql.integer("SELECT count(*) FROM sqlite_schema WHERE name IN "
                              "('previous_events','database_state')"), 0);
        EXPECT_EQ(sql.counters(), "9");
        sql.exec("DROP INDEX events_ingestion_id");
        SQLiteDatabase upgraded(directory);
        EXPECT_EQ(upgraded.last_ingestion_id(), 1);
        EXPECT_EQ(upgraded.checkpoint(id, 4), (Checkpoint{9, 123}));
    }


    TEST_F(SQLiteTest, ReopenRejectsInconsistentOrUnsupportedLayouts)
    {
        unsigned index{};
        for (const auto* change : {
                "PRAGMA user_version=99", "PRAGMA user_version=0", "DROP INDEX events_ingestion_id",
                "PRAGMA user_version=1", "ALTER TABLE events DROP COLUMN process",
                "DROP INDEX events_ingestion_id; CREATE INDEX events_ingestion_id ON events(received_ns)",
                "DROP INDEX events_ingestion_id; CREATE INDEX events_ingestion_id ON events(ingestion_id)",
                "DROP INDEX events_ingestion_id; CREATE UNIQUE INDEX events_ingestion_id ON events(counter)",
                "DROP INDEX events_ingestion_id; CREATE UNIQUE INDEX events_ingestion_id ON events(ingestion_id) "
                "WHERE ingestion_id>0",
                "PRAGMA ignore_check_constraints=ON; UPDATE events SET ingestion_id=0",
                "DROP TABLE database_state", "DELETE FROM database_state",
                "UPDATE database_state SET last_ingestion_id=0"}) {
            SCOPED_TRACE(change);
            const auto folder = directory / std::to_string(++index);
            {
                SQLiteDatabase db(folder);
                db.store(id, 0, snapshot({{}}));
            }
            Sql sql(folder / "logweaver.db");
            sql.exec(change);
            EXPECT_THROW((SQLiteDatabase{folder}), DatabaseError);
        }
    }


    TEST_F(SQLiteTest, EventDefinitionAcceptsFormattingAndRequiresPositiveIdentifiers)
    {
        legacy_database(directory);
        Sql sql(path);
        const auto original = sql.scalar("SELECT sql FROM sqlite_schema WHERE name='events'");
        const auto position = original.find("PRIMARY KEY");
        ASSERT_NE(position, original.npos);
        SQLiteDatabase{directory};
        const auto ddl = sql.scalar("SELECT sql FROM sqlite_schema WHERE name='events'");
        struct Variant { const char* column; bool compatible; };
        const Variant variants[]{
            {"ingestion_id integer not null check(ingestion_id/**/>=1)", true},
            {"ingestion_id INTEGER NOT NULL CHECK(ingestion_id>=0)", false},
            {"ingestion_id INTEGER NOT NULL", false},
            {"ingestion_id INTEGER CHECK(ingestion_id>=1)", false},
            {"ingestion_id INTEGER NOT NULL DEFAULT 1 CHECK(ingestion_id>=1)", false},
            {"ingestion_id TEXT NOT NULL CHECK(ingestion_id>=1)", false}
        };
        for (const auto& variant : variants) {
            SCOPED_TRACE(variant.column);
            auto definition = original;
            definition.insert(position, std::string(variant.column) + ", ");
            sql.exec("DROP TABLE events");
            sql.exec(definition.c_str());
            sql.exec("CREATE INDEX events_utc_ns ON events(utc_ns);"
                     "CREATE UNIQUE INDEX events_ingestion_id ON events(ingestion_id)");
            if (variant.compatible) {
                EXPECT_TRUE(ddl::same_definition(definition, ddl + ";"));
                EXPECT_NO_THROW((SQLiteDatabase{directory}));
            } else {
                EXPECT_THROW((SQLiteDatabase{directory}), DatabaseError);
            }
        }
    }


    TEST_F(SQLiteTest, VersionTwoReopensWhileWriterHasUncommittedChanges)
    {
        Checkpoint saved;
        {
            SQLiteDatabase db(directory);
            db.store(id, 4, snapshot({{.message = "one"}, {.message = "two"}}));
            saved = db.checkpoint(id, 4);
        }
        Sql writer(path);
        EXPECT_EQ(writer.integer("SELECT [notnull] FROM pragma_table_xinfo('database_state') WHERE name='id'"), 0);
        writer.exec("BEGIN IMMEDIATE; UPDATE database_state SET last_ingestion_id=7");
        SQLiteDatabase reopened(directory);
        EXPECT_EQ(reopened.last_ingestion_id(), 2);
        EXPECT_EQ(reopened.checkpoint(id, 4), saved);
        EXPECT_EQ(reopened.event_crc(id, 2), saved.record_crc);
        writer.exec("ROLLBACK");
        EXPECT_EQ(writer.scalar("SELECT group_concat(message) FROM (SELECT message FROM events ORDER BY counter)"),
                  "one,two");
        EXPECT_EQ(writer.integer("SELECT count(*) FROM events WHERE ingestion_id=counter"), 2);
        EXPECT_EQ(writer.integer("PRAGMA user_version"), 2);
    }


    TEST_F(SQLiteTest, EquivalentVersionOneStateAndGuardFormattingUpgrades)
    {
        struct Definitions { const char* state; const char* guard; };
        const Definitions variants[]{
            {"CREATE TABLE database_state ( id   INTEGER  PRIMARY KEY CHECK ( id =  1 ) , "
             "last_batch_id INTEGER  NOT NULL CHECK ( last_batch_id >=  0 ) ) STRICT",
             "CREATE TRIGGER events_require_batch BEFORE INSERT ON events WHEN NEW . batch_id <= 0 "
             "BEGIN SELECT RAISE ( ABORT , 'A positive batch_id is required' ) ; END"},
            {"CREATE TABLE database_state(id INTEGER PRIMARY KEY CHECK(id=1),"
             "last_batch_id INTEGER NOT NULL CHECK(last_batch_id>=0))STRICT",
             "CREATE TRIGGER events_require_batch BEFORE INSERT ON events WHEN NEW.batch_id<=0 "
             "BEGIN SELECT RAISE(ABORT,'A positive batch_id is required');END"},
            {R"(create table database_state(
                    id integer Primary Key check(
                        id=1),

                    last_batch_id integer not null
                        CHECK(last_batch_id >= 0)
                ) strict)",
             R"(Create Trigger events_require_batch
                  before insert on events
                  when new.batch_id<=0
                begin
                    select Raise(abort,
                        'A positive batch_id is required');
                end)"},
            {R"(CREATE TABLE database_state(
                  id INTEGER PRIMARY/**/KEY CHECK(id /* singleton */ =1), -- version 1
                  last_batch_id INTEGER NOT NULL CHECK(last_batch_id>=/* floor */0)) STRICT)",
             R"(CREATE TRIGGER events_require_batch BEFORE/* timing */INSERT ON events
                  WHEN NEW.batch_id <= 0 -- guard
                  BEGIN SELECT RAISE(ABORT, /* message */ 'A positive batch_id is required'); END)"}
        };
        unsigned index{};
        for (const auto& variant : variants) {
            SCOPED_TRACE(variant.state);
            const auto folder = root / std::to_string(++index);
            version_one_database(folder);
            Sql sql(folder / "logweaver.db");
            sql.exec("DELETE FROM events");
            sql.exec("DROP TABLE database_state; DROP TRIGGER events_require_batch");
            sql.exec(variant.state);
            sql.exec("INSERT INTO database_state VALUES(1,0)");
            sql.exec(variant.guard);
            SQLiteDatabase reopened(folder);
            EXPECT_EQ(reopened.last_ingestion_id(), 0);
            EXPECT_THROW(sql.exec(legacy_insert), std::runtime_error);
            EXPECT_TRUE(sql.counters().empty());
        }
    }


    TEST_F(SQLiteTest, StateConstraintsAreRequiredEvenForPlausibleRows)
    {
        SQLiteDatabase{directory};
        Sql sql(path);
        for (const auto* columns : {
                "id INTEGER PRIMARY KEY, last_ingestion_id INTEGER NOT NULL CHECK(last_ingestion_id>=0)",
                "id INTEGER PRIMARY KEY CHECK(id=2), last_ingestion_id INTEGER NOT NULL CHECK(last_ingestion_id>=0)",
                "id INTEGER PRIMARY KEY CHECK(id>=1), last_ingestion_id INTEGER NOT NULL CHECK(last_ingestion_id>=0)",
                "id INTEGER PRIMARY KEY CHECK(id=1), last_ingestion_id INTEGER NOT NULL",
                "id INTEGER PRIMARY KEY CHECK(id=1), last_ingestion_id INTEGER NOT NULL CHECK(last_ingestion_id>=-1)",
                "id INTEGER PRIMARY KEY CHECK(id=1), last_ingestion_id INTEGER NOT NULL CHECK(last_ingestion_id<=0)",
                "id INTEGER PRIMARY KEY CHECK(id=1), last_ingestion_id INTEGER NOT NULL /* CHECK(last_ingestion_id>=0) */"}) {
            SCOPED_TRACE(columns);
            sql.exec(("DROP TABLE database_state; CREATE TABLE database_state(" +
                      std::string(columns) + ") STRICT").c_str());
            sql.exec(std::string_view(columns).find("id=2") != std::string_view::npos
                     ? "INSERT INTO database_state VALUES(2,0)" : "INSERT INTO database_state VALUES(1,0)");
            EXPECT_THROW((SQLiteDatabase{directory}), DatabaseError);
        }
    }


    TEST_F(SQLiteTest, StateLayoutMustMatchTheStrictRowidTable)
    {
        SQLiteDatabase{directory};
        Sql sql(path);
        for (const auto* layout : {
                "(id INTEGER PRIMARY KEY, last_ingestion_id INTEGER NOT NULL)",
                "(id INTEGER PRIMARY KEY, last_ingestion_id INTEGER NOT NULL) STRICT, WITHOUT ROWID",
                "(id INT PRIMARY KEY, last_ingestion_id INTEGER NOT NULL) STRICT",
                "(id INTEGER NOT NULL, last_ingestion_id INTEGER PRIMARY KEY) STRICT",
                "(id INTEGER PRIMARY KEY, last_ingestion_id INTEGER) STRICT",
                "(id INTEGER PRIMARY KEY, last_ingestion_id INTEGER NOT NULL DEFAULT 0) STRICT",
                "(id INTEGER PRIMARY KEY, last_ingestion_id TEXT NOT NULL) STRICT",
                "(id INTEGER PRIMARY KEY, wrong_name INTEGER NOT NULL) STRICT",
                "(id INTEGER PRIMARY KEY, last_ingestion_id INTEGER NOT NULL, extra INTEGER) STRICT"}) {
            SCOPED_TRACE(layout);
            sql.exec(("DROP TABLE database_state; CREATE TABLE database_state" + std::string(layout)).c_str());
            sql.exec(std::string_view(layout).find("wrong_name") != std::string_view::npos
                     ? "INSERT INTO database_state VALUES(1,0)"
                     : "INSERT INTO database_state(id,last_ingestion_id) VALUES(1,0)");
            EXPECT_THROW((SQLiteDatabase{directory}), DatabaseError);
        }
    }


    TEST_F(SQLiteTest, GuardMustRejectUnnumberedEventInserts)
    {
        version_one_database(directory);
        Sql sql(path);
        sql.exec("DROP TRIGGER events_require_batch");
        EXPECT_THROW((SQLiteDatabase{directory}), DatabaseError);
        sql.exec("CREATE TABLE other_events(batch_id INTEGER)");
        constexpr auto abort = " BEGIN SELECT RAISE(ABORT,'A positive batch_id is required'); END";
        struct Guard { const char* condition; const char* body; };
        const Guard guards[]{
            {"BEFORE INSERT ON events", " BEGIN SELECT 1; END"},
            {"BEFORE INSERT ON other_events WHEN NEW.batch_id<=0", abort},
            {"AFTER INSERT ON events WHEN NEW.batch_id<=0", abort},
            {"BEFORE UPDATE ON events WHEN NEW.batch_id<=0", abort},
            {"BEFORE INSERT ON events WHEN NEW.batch_id<0", abort},
            {"BEFORE INSERT ON events WHEN NEW.batch_id<=1", abort},
            {"BEFORE INSERT ON events WHEN NEW.batch_id<=0", " BEGIN SELECT RAISE(IGNORE); END"},
            {"BEFORE INSERT ON events WHEN NEW.batch_id<=0",
             " BEGIN SELECT RAISE(ABORT,'A positive  batch_id is required'); END"}
        };
        for (const auto& guard : guards) {
            const auto program = std::string(guard.condition) + guard.body;
            SCOPED_TRACE(program);
            sql.exec(("DROP TRIGGER IF EXISTS events_require_batch; CREATE TRIGGER events_require_batch " + program).c_str());
            EXPECT_THROW((SQLiteDatabase{directory}), DatabaseError);
        }
    }


    TEST_F(SQLiteTest, ReformattedDefinitionsPreserveHistoryAndContinueNumbering)
    {
        legacy_database(directory);
        Checkpoint saved;
        {
            SQLiteDatabase db(directory);
            db.store(id, 4, snapshot({{.message = "one"}, {.message = "two", .blob = as_blob("data")}}, 9));
            db.store(id, 4, snapshot({{.message = "three"}}, 11));
            saved = db.checkpoint(id, 4);
        }
        Sql sql(path);
        constexpr auto contents = R"(
            SELECT group_concat(row_data) FROM (
                SELECT hex(storage_id)||':'||counter||':'||record_crc||':'||hex(message)||':'||hex(blob)||':'||ingestion_id
                AS row_data FROM events ORDER BY counter
            )
        )";
        const auto before = sql.scalar(contents);
        sql.exec(R"(
            BEGIN;
            CREATE TEMP TABLE saved AS SELECT * FROM database_state;
            DROP TABLE database_state;
            CREATE TABLE database_state(id INTEGER PRIMARY KEY CHECK(id=1),
                last_ingestion_id INTEGER NOT NULL CHECK(last_ingestion_id>=0)) STRICT;
            INSERT INTO database_state SELECT * FROM saved;
            COMMIT;
        )");
        const auto revision = sql.integer("PRAGMA data_version");
        SQLiteDatabase db(directory);
        EXPECT_EQ(sql.integer("PRAGMA data_version"), revision);
        EXPECT_EQ(sql.integer("PRAGMA user_version"), 2);
        EXPECT_EQ(sql.scalar(contents), before);
        EXPECT_EQ(sql.integer("SELECT ingestion_id FROM events WHERE counter=9"), 1);
        EXPECT_EQ(db.checkpoint(id, 4), saved);
        EXPECT_EQ(db.last_ingestion_id(), 4);
        db.store(id, 4, snapshot({{.message = "next"}}, 12));
        EXPECT_EQ(sql.integer("SELECT ingestion_id FROM events WHERE counter=13"), 5);
        EXPECT_EQ(db.last_ingestion_id(), 5);
    }


    TEST_F(SQLiteTest, ExpectedDdlCanBeReformattedIndependently)
    {
        version_one_database(directory);
        Sql sql(path);
        const auto table = sql.scalar("SELECT sql FROM sqlite_schema WHERE name='database_state'");
        const auto trigger = sql.scalar("SELECT sql FROM sqlite_schema WHERE name='events_require_batch'");
        EXPECT_TRUE(ddl::same_definition(table,
            "create table database_state(id INTEGER primary key check(id=1),"
            "last_batch_id INTEGER not null check(last_batch_id>=0)) strict"));
        EXPECT_TRUE(ddl::same_definition(trigger,
            "create trigger events_require_batch before insert on events when new.batch_id<=0 "
            "begin select raise(abort,/**/'A positive batch_id is required');end"));
        EXPECT_TRUE(ddl::same_definition("SELECT 'it''s -- /*data*/'", "select/**/'it''s -- /*data*/'"));
        EXPECT_FALSE(ddl::same_definition("SELECT 'A--b'", "SELECT 'a--b'"));
        EXPECT_FALSE(ddl::same_definition("PRIMARYKEY", "PRIMARY/**/KEY"));
        EXPECT_FALSE(ddl::same_definition("id=10", "id=1 0"));
        EXPECT_FALSE(ddl::same_definition("x>=0", "x> =0"));
        EXPECT_FALSE(ddl::same_definition("id=1 /*", "id=1"));
    }


    TEST(SQLiteDefinitionTest, OnlyOneFinalTerminatorIsOptional)
    {
        using ddl::same_definition;
        constexpr auto plain = "CREATE TABLE t(id INTEGER)";
        constexpr auto terminated = "CREATE TABLE t(id INTEGER);";
        constexpr auto commented = "CREATE TABLE t(id INTEGER) /* before */ \n; -- after\n /* end */ ";
        EXPECT_TRUE(same_definition(plain, terminated));
        EXPECT_TRUE(same_definition(terminated, plain));
        EXPECT_TRUE(same_definition(plain, commented));
        EXPECT_TRUE(same_definition(commented, plain));
        EXPECT_TRUE(same_definition(commented, terminated));
        for (const auto* repeated : {"CREATE TABLE t(id INTEGER);;", "CREATE TABLE t(id INTEGER); /* gap */ ;"}) {
            for (const auto* single_or_none : {plain, terminated}) {
                EXPECT_FALSE(same_definition(single_or_none, repeated));
                EXPECT_FALSE(same_definition(repeated, single_or_none));
            }
        }
        EXPECT_FALSE(same_definition(plain, "CREATE TABLE t(id INTEGER); SELECT 1"));
        EXPECT_FALSE(same_definition(plain, "CREATE TABLE t(id INTEGER); /* incomplete"));
        EXPECT_FALSE(same_definition("SELECT 'a;b'", "SELECT 'ab';"));
        EXPECT_TRUE(same_definition("SELECT 'a;b'", "SELECT 'a;b';"));
    }


    TEST_F(SQLiteTest, CatalogDefinitionsAcceptOptionalTerminator)
    {
        version_one_database(directory);
        Sql sql(path);
        const auto table = sql.scalar("SELECT sql FROM sqlite_schema WHERE name='database_state'");
        const auto trigger = sql.scalar("SELECT sql FROM sqlite_schema WHERE name='events_require_batch'");
        constexpr auto state_ddl = "CREATE TABLE database_state(id INTEGER PRIMARY KEY CHECK(id=1),"
                                   "last_batch_id INTEGER NOT NULL CHECK(last_batch_id>=0)) STRICT;";
        constexpr auto guard_ddl = "CREATE TRIGGER events_require_batch BEFORE INSERT ON events "
                                   "WHEN NEW.batch_id<=0 BEGIN SELECT RAISE(ABORT,'A positive batch_id is required'); END;";
        EXPECT_TRUE(ddl::same_definition(table, state_ddl));
        EXPECT_TRUE(ddl::same_definition(trigger, guard_ddl));
        EXPECT_TRUE(ddl::same_definition(guard_ddl, trigger));

        std::string missing_internal = guard_ddl;
        missing_internal.erase(missing_internal.find(';'), 1);
        EXPECT_FALSE(ddl::same_definition(trigger, missing_internal));
        EXPECT_FALSE(ddl::same_definition(missing_internal, guard_ddl));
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
                               "WHERE type='INTEGER' AND [notnull]=1"), 11);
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
        EXPECT_EQ(reopened.last_ingestion_id(), 3);
        EXPECT_EQ(Sql(path).integer("SELECT count(*) FROM events WHERE ingestion_id=counter"), 3);
        EXPECT_EQ(Sql(path).integer("SELECT record_crc FROM events WHERE counter=1"), records.front().crc());
        EXPECT_EQ(Sql(path).integer("SELECT record_crc FROM events WHERE counter=2 AND severity=0"),
                  (*std::next(records.begin())).crc());
        EXPECT_EQ(Sql(path).integer("SELECT record_crc FROM events WHERE counter=3 AND severity=0"), crc);
        EXPECT_EQ(Sql(path).counters(), "1,2,3");
        Sql(path).exec("UPDATE events SET record_crc=(record_crc+1)%4294967296 WHERE counter=3");
        EXPECT_THROW(reopened.store(id, 0, records), ConsistencyError);
        EXPECT_THROW(reopened.store(id, 0, snapshot({{}}, 3)), ConsistencyError);
        EXPECT_EQ(reopened.checkpoint(id, 0), (Checkpoint{3, crc}));
        EXPECT_FALSE(reopened.event_crc(id, 4));
        Sql(path).exec(("UPDATE events SET record_crc=" + std::to_string(crc) + " WHERE counter=3").c_str());
        const auto conflict = snapshot({{.time_base = maximum, .message = "different"}}, 2);
        EXPECT_EQ(reopened.store(id, 0, conflict), (StoreResult{1, 3, crc, conflict.back().crc()}));
        EXPECT_EQ(reopened.checkpoint(id, 0), (Checkpoint{3, crc}));
    }

    TEST_F(SQLiteTest, CollisionAtStartPreservesOriginalRingAndCommitsSuffix)
    {
        SQLiteDatabase db(directory);
        db.store(id, 1, snapshot({{.message = "original"}}));
        const auto saved = db.checkpoint(id, 1);
        const auto mixed = snapshot({{.message = "conflict"}, {}});
        EXPECT_EQ(db.store(id, 1, mixed), (StoreResult{1, 1, saved.record_crc, mixed.front().crc()}));
        EXPECT_EQ(db.checkpoint(id, 1), (Checkpoint{2, mixed.back().crc()}));
        EXPECT_EQ(db.store(id, 2, snapshot({{.message = "other ring"}})).collisions, 1u);
        EXPECT_EQ(db.store(id, 2, snapshot({{.pid = maximum}})).collisions, 1u);
        EXPECT_EQ(db.checkpoint(id, 2), saved);
        EXPECT_EQ(db.store(id, 3, snapshot({{.message = "original"}})), StoreResult{});
        EXPECT_EQ(db.checkpoint(id, 3), saved);
        EXPECT_EQ(Sql(path).scalar("SELECT message FROM events WHERE counter=1 AND ring=1"), "original");
        EXPECT_EQ(db.maximum_counter(id), 2u);
        Sql(path).exec("UPDATE events SET record_crc=(record_crc+1)%4294967296 WHERE counter=1");
        EXPECT_THROW(db.store(id, 1, snapshot({{.message = "original"}})), ConsistencyError);
        EXPECT_EQ(db.checkpoint(id, 2), saved);
    }


    TEST_F(SQLiteTest, MixedSnapshotCommitsOnlyValidRowsAndReportsAfterAtomicPublication)
    {
        SQLiteDatabase db(directory);
        db.store(id, 0, snapshot({{.message = "old-102"}}, 101));
        const auto crc = db.checkpoint(id, 0).record_crc;
        db.store(id, 0, snapshot({{.message = "old-104"}}, 103));
        const auto records = snapshot({{}, {}, {}, {}, {}}, 100);
        Sql file(path);
        file.exec("CREATE TRIGGER fail BEFORE INSERT ON checkpoints BEGIN SELECT RAISE(ABORT,'fail'); END");
        EXPECT_THROW(db.store(id, 1, records), DatabaseError);
        EXPECT_EQ(file.counters(), "102,104");
        EXPECT_EQ(db.last_ingestion_id(), 2);
        EXPECT_EQ(db.checkpoint(id, 1), Checkpoint{});
        file.exec("DROP TRIGGER fail");
        const StoreResult expected{2, 102, crc, (*std::next(records.begin())).crc()};
        EXPECT_EQ(db.store(id, 1, records), expected);
        const Checkpoint saved{105, records.back().crc()};
        EXPECT_EQ(db.checkpoint(id, 1), saved);
        SQLiteDatabase retry(directory);
        EXPECT_EQ(retry.store(id, 1, records), expected);
        EXPECT_EQ(retry.store(id, 1, snapshot({{}}, 101)).collisions, 1u);
        EXPECT_EQ(retry.checkpoint(id, 1), saved);
        EXPECT_EQ(file.counters(), "101,102,103,104,105");
        EXPECT_EQ(retry.last_ingestion_id(), 5);
        EXPECT_EQ(file.scalar("SELECT group_concat(ingestion_id) FROM "
                              "(SELECT ingestion_id FROM events ORDER BY counter)"), "3,1,4,2,5");
        EXPECT_EQ(file.scalar("SELECT message FROM events WHERE ring=0 AND counter=102"), "old-102");
        EXPECT_EQ(file.scalar("SELECT message FROM events WHERE ring=0 AND counter=104"), "old-104");
        EXPECT_EQ(file.integer("SELECT count(*) FROM events WHERE ring=1"), 3);
    }


    TEST_F(SQLiteTest, AllConflictsAndExpiredCrossRingTailsUseOneAuthoritativeCrc)
    {
        SQLiteDatabase db(directory, {.retention_days = 1});
        db.store(id, 0, snapshot({{}, {}, {}}));
        const auto saved = db.checkpoint(id, 0);
        const auto conflict = snapshot({{.message = "a"}, {.message = "b"}, {.message = "c"}});
        EXPECT_EQ(db.store(id, 1, conflict).collisions, 3u);
        EXPECT_EQ(db.last_ingestion_id(), 3);
        EXPECT_EQ(Sql(path).integer("SELECT count(*) FROM events WHERE ingestion_id=counter"), 3);
        EXPECT_EQ(db.checkpoint(id, 1), saved);
        EXPECT_EQ(db.store(id, 1, conflict).collisions, 3u);
        EXPECT_EQ(Sql(path).integer("SELECT count(*) FROM events WHERE ring=0"), 3);
        db.maintain();
        EXPECT_EQ(db.store(id, 1, conflict).collisions, 1u);
        EXPECT_EQ(db.store(id, 2, snapshot({{.message = "other"}}, 2)).collisions, 1u);
        EXPECT_EQ(db.checkpoint(id, 2), saved);
        EXPECT_EQ(db.store(id, 3, snapshot({{}}, 2)), StoreResult{});
        EXPECT_EQ(db.checkpoint(id, 3), saved);
        EXPECT_TRUE(Sql(path).counters().empty());
        Sql(path).exec("UPDATE checkpoints SET record_crc=(record_crc+1)%4294967296 WHERE ring=1");
        EXPECT_THROW(db.store(id, 2, snapshot({{}}, 2)), ConsistencyError);
        EXPECT_EQ(db.checkpoint(id, 2), saved);
    }


    TEST_F(SQLiteTest, MalformedEvidenceAndMissingIdentityRemainErrors)
    {
        SQLiteDatabase db(directory);
        Sql file(path);
        file.exec("CREATE TRIGGER vanish BEFORE INSERT ON events BEGIN SELECT RAISE(IGNORE); END");
        EXPECT_THROW(db.store(id, 1, snapshot({{}})), ConsistencyError);
        EXPECT_EQ(db.checkpoint(id, 1), Checkpoint{});
        file.exec("DROP TRIGGER vanish");
        db.store(id, 1, snapshot({{}}));
        file.exec("UPDATE checkpoints SET record_crc=4294967296");
        EXPECT_THROW(db.store(id, 1, snapshot({{}})), ConsistencyError);
        file.exec("UPDATE checkpoints SET counter=-1,record_crc=0");
        EXPECT_THROW(db.store(id, 1, snapshot({{}})), ConsistencyError);
        EXPECT_EQ(file.counters(), "1");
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
        EXPECT_EQ(db.store(id, 2, snapshot({{.time_base = day}})).collisions, 1u);
        EXPECT_EQ(db.checkpoint(id, 2), saved);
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
        EXPECT_EQ(reader.integer("SELECT last_ingestion_id FROM database_state"), 0);
        EXPECT_EQ(reader.integer("SELECT count(*) FROM events"), 0);
        reader.exec("COMMIT");
        EXPECT_EQ(reader.integer("SELECT last_ingestion_id FROM database_state"), 3);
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
        EXPECT_EQ(db.store(id, 0, snapshot({{}, {.message = "different"}})).collisions, 1u);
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


    TEST_F(SQLiteTest, CompleteExpirationSurvivesRestartAndReportsCheckpointCollision)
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
        EXPECT_EQ(reopened.store(id, 0, snapshot({{.message = "collision"}}, limit - 1)).collisions, 1u);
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
                               utc_ns, hostname, process, pid, tid, severity, tag, message, format, blob, ingestion_id)
            SELECT storage_id, n, 0, 0, 0, 10004-n, 0, 10004-n, '', '', 0, 0, 1, '', '', '', X'', n
            FROM events, seq WHERE counter=1;
            UPDATE database_state SET last_ingestion_id=10003;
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
        const auto saved = db.checkpoint(uuid, 1);
        Collector collector(storage, db);
        EXPECT_NE(storage.lock()->buffer(0)->last()->record.message().find("event identity collision"),
                  std::string_view::npos);
        collector.collect_once();
        EXPECT_EQ(db.checkpoint(uuid, 1), saved);
        EXPECT_FALSE(db.event_crc(uuid, 1));
    }


    TEST_F(SQLiteTest, RepeatedReconciliationFindsOlderConflictWithOrWithoutLiveCheckpoint)
    {
        constexpr std::array<std::uint64_t, 3> sizes{8192, 4096, 4096};
        for (bool present : {true, false}) {
            SCOPED_TRACE(present);
            const auto live = root / (present ? "present.lw" : "absent.lw");
            const auto folder = directory / (present ? "present" : "absent");
            Uuid uuid;
            Checkpoint saved;
            std::uint32_t original{};
            {
                Storage storage(live, sizes);
                uuid = storage.lock()->metadata()->storage_uuid;
                ASSERT_TRUE(storage.lock()->write(1, {.message = "one"}));
                if (present)
                    ASSERT_TRUE(storage.lock()->write(1, {.message = "two"}));
                else
                    storage.verify(2);
                SQLiteDatabase db(folder);
                db.store(uuid, 1, snapshot({{.message = "one"}, {.message = "two"}}));
                db.store(uuid, 2, snapshot({{.message = "three"}}, 2));
                saved = db.checkpoint(uuid, 1);
                if (present)
                    ASSERT_EQ(storage.lock()->buffer(1)->last()->record.crc(), saved.record_crc);
                Sql(folder / "logweaver.db").exec("UPDATE events SET record_crc=(record_crc+1)%4294967296 "
                                                 "WHERE counter=1");
                original = db.event_crc(uuid, 1).value();
                ASSERT_EQ(storage.lock()->counter(), 2u);
            }
            for (unsigned start = 1; start <= 2; ++start) {
                Storage storage(live);
                SQLiteDatabase db(folder);
                Collector collector(storage, db);
                EXPECT_EQ(db.event_crc(uuid, 1), original);
                EXPECT_EQ(db.checkpoint(uuid, 1), saved);
                EXPECT_EQ(Sql(folder / "logweaver.db").counters(), "1,2,3");
                auto access = storage.lock();
                EXPECT_GT(access->counter().value(), 3u);
                const auto system = access->buffer(0);
                ASSERT_TRUE(system);
                unsigned reports{};
                for (const auto record : *system) {
                    if (record.message().starts_with("event identity collision")) {
                        ++reports;
                        EXPECT_NE(record.message().find("phase=reconciliation"), std::string_view::npos);
                        EXPECT_NE(record.message().find("ring=1 counter=1"), std::string_view::npos);
                    }
                }
                EXPECT_EQ(reports, start);
            }
        }
    }


    TEST_F(SQLiteTest, WritersReuseCountersBeforeRecoveryWithAndWithoutRetention)
    {
        constexpr std::array<std::uint64_t, 3> sizes{16384, 4096, 4096};
        for (bool expire : {false, true}) {
            SCOPED_TRACE(expire);
            const auto folder = root / (expire ? "expired" : "surviving");
            ASSERT_TRUE(fs::create_directory(folder));
            const auto live = folder / "events.lw";
            const auto stale = folder / "offline.lw";
            const auto file = folder / "logweaver.db";
            Uuid uuid;
            Checkpoint saved;
            {
                Storage storage(live, sizes);
                uuid = storage.lock()->metadata()->storage_uuid;
                ASSERT_TRUE(storage.lock()->write(1, {.message = "first"}));
            }
            fs::copy_file(live, stale);
            {
                Storage storage(live);
                ASSERT_TRUE(storage.lock()->write(1, {.message = "original two"}));
                ASSERT_TRUE(storage.lock()->write(1, {.message = "original three"}));
                ASSERT_TRUE(storage.lock()->write(2, {.message = "four"}));
                SQLiteDatabase db(folder, {.retention_days = 1});
                Collector(storage, db).collect_once();
                saved = db.checkpoint(uuid, 1);
                ASSERT_EQ(saved.counter, 3u);
                if (expire)
                    db.maintain();
                EXPECT_EQ(db.maximum_counter(uuid), 4u);
            }
            fs::copy_file(stale, live, fs::copy_options::overwrite_existing);
            counter_t next{};
            {
                Storage storage(live);
                ASSERT_EQ(storage.lock()->write(1, {.message = "reused two"}).counter, 2u);
                ASSERT_EQ(storage.lock()->write(1, {.message = "reused three"}).counter, 3u);
                ASSERT_EQ(storage.lock()->validate(), RingError::none);
                SQLiteDatabase db(folder);
                Collector collector(storage, db);
                EXPECT_GT(storage.lock()->counter().value(), 4u);
                collector.collect_once();
                EXPECT_EQ(db.checkpoint(uuid, 1), saved);
                const auto report = Sql(file).scalar("SELECT message FROM events WHERE message LIKE "
                                                     "'event identity collision:%'");
                EXPECT_NE(report.find(expire ? "counter=3 " : "counter=2 "), report.npos);
                EXPECT_NE(report.find(expire ? "collisions=1 " : "collisions=2 "), report.npos);
                next = storage.lock()->write(1, {.message = "after recovery"}).counter;
                ASSERT_GT(next, 4u);
                collector.collect_once();
                collector.collect_once();
                EXPECT_EQ(db.checkpoint(uuid, 1).counter, next);
            }
            Storage storage(live);
            SQLiteDatabase db(folder);
            Collector restarted(storage, db);
            restarted.collect_once();
            const auto floor = storage.lock()->counter();
            restarted.collect_once();
            EXPECT_EQ(storage.lock()->counter(), floor);
            EXPECT_EQ(db.checkpoint(uuid, 1).counter, next);
            Sql sql(file);
            EXPECT_EQ(sql.integer("SELECT count(*) FROM events WHERE message LIKE 'reused%'"), 0);
            EXPECT_EQ(sql.integer("SELECT count(*) FROM events WHERE message='after recovery'"), 1);
            EXPECT_EQ(sql.integer("SELECT count(*) FROM events WHERE counter<=4"), expire ? 0 : 4);
            if (!expire) {
                EXPECT_EQ(db.event_crc(uuid, 3), saved.record_crc);
                EXPECT_EQ(sql.scalar("SELECT message FROM events WHERE counter=2"), "original two");
                EXPECT_EQ(sql.scalar("SELECT message FROM events WHERE counter=3"), "original three");
            }
        }
    }


    TEST_F(SQLiteTest, FirstPassKeepsExpiredEvidenceWhileSmallerRingAdvances)
    {
        constexpr std::array<std::uint64_t, 3> sizes{16384, 2048, 4096};
        Storage storage(root / "events.lw", sizes);
        const auto uuid = storage.lock()->metadata()->storage_uuid;
        SQLiteDatabase db(directory, {.retention_days = 1});
        db.store(uuid, 1, snapshot({{.message = "expired"}}));
        const auto saved = db.checkpoint(uuid, 1);
        db.maintain();
        ASSERT_TRUE(storage.lock()->write(2, {.message = "conflicting"}));
        ASSERT_TRUE(storage.lock()->write(1, {.message = "new"}));
        Collector collector(storage, db);
        collector.collect_once();
        collector.collect_once();
        EXPECT_EQ(db.checkpoint(uuid, 1).counter, 2u);
        EXPECT_EQ(db.checkpoint(uuid, 2), saved);
        EXPECT_FALSE(db.event_crc(uuid, 1));
        EXPECT_EQ(Sql(path).integer("SELECT count(*) FROM events WHERE message LIKE 'event identity collision:%'"), 1);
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
        EXPECT_EQ(reopened.last_ingestion_id(), 3);
        EXPECT_EQ(Sql(path).scalar("SELECT group_concat(ingestion_id) FROM "
                                   "(SELECT ingestion_id FROM events ORDER BY counter)"), "2,1,3");
    }

} // namespace logweaver::impl::daemon
