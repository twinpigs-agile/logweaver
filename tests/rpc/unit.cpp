// File: tests/rpc/unit.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/rpc/worker.hpp"
#include "../../src/daemon/sqlitedatabase.hpp"
#include "../../src/platform/clock.hpp"
#include "../daemon/sql.hpp"
#include <capnp/message.h>
#include <gtest/gtest.h>
#include <latch>

namespace logweaver::impl::rpc
{
    TEST(Rpc, TypedValues)
    {
        capnp::MallocMessageBuilder msg;
        auto input = msg.initRoot<wire::Input>();
        input.setProgram("time >= @1970-01-01T00:00Z AND pid = $id");
        auto p = input.initParameters(16);
        using S = wire::Scalar;
        auto scalar = [&](unsigned i, S s) {
            p[i].setName("v" + std::to_string(i));
            p[i].initType().setScalar(s);
            return p[i].initValue();
        };
        scalar(0, S::INTEGER).setInteger(INT64_MAX);
        p[0].setName("ID");
        scalar(1, S::INTEGER).setInteger(INT64_MIN);
        scalar(2, S::BOOLEAN).setBoolean(true);
        scalar(3, S::REAL).setReal(1.25);
        std::string utf8{"a\0\xc3\xa9", 4};
        scalar(4, S::TEXT).setText(bytes(utf8));
        scalar(5, S::BINARY).setBinary(bytes(utf8));
        auto u = scalar(6, S::UUID).initUuid();
        u.setHigh(23);
        u.setLow(UINT64_MAX);
        scalar(7, S::TIMESTAMP).setTimestamp(123456789123456789LL);
        scalar(8, S::DURATION).setDuration(-1);
        auto d = scalar(9, S::DATE).initDate();
        d.setYear(2026);
        d.setMonth(12);
        d.setDay(1);
        scalar(10, S::TIME_OF_DAY).setTimeOfDay(43200000000001LL);
        scalar(11, S::SEVERITY).setSeverity(4);
        scalar(12, S::TEXT).setNull();
        p[12].getType().setNullable(true);
        p[13].setName("empty");
        p[13].initType().initList().setScalar(S::BOOLEAN);
        p[13].initValue().initList(0);
        p[14].setName("pairs");
        auto pair = p[14].initType().initList().initTuple(2);
        pair[0].setScalar(S::TEXT);
        pair[1].setScalar(S::INTEGER);
        auto vals = p[14].initValue().initList(1)[0].initTuple(2);
        vals[0].initText(0);
        vals[1].setInteger(1);
        scalar(15, S::BINARY).initBinary(0);
        Selection sel{decode(input)};
        auto& values = sel.input.values;
        auto value = [&](unsigned i) { return std::get<q::Value>(values[i].expression); };
        EXPECT_EQ(value(0), q::Value{int64_t(INT64_MAX)});
        EXPECT_EQ(value(1), q::Value{int64_t(INT64_MIN)});
        EXPECT_EQ(value(2), q::Value{true});
        EXPECT_EQ(value(3), q::Value{1.25});
        EXPECT_EQ(value(4), q::Value{utf8});
        EXPECT_EQ(std::get<q::Binary>(value(5)).size(), 4);
        EXPECT_EQ(value(6), (q::Value{Uuid{23, UINT64_MAX}}));
        EXPECT_EQ(value(7), q::Value{q::Timestamp{123456789123456789LL}});
        EXPECT_EQ(value(8), q::Value{q::Duration{-1}});
        EXPECT_EQ(value(9), (q::Value{q::Date{2026, 12, 1}}));
        EXPECT_EQ(value(11), q::Value{static_cast<Severity>(4)});
        EXPECT_EQ(value(10), q::Value{q::TimeOfDay{43200000000001LL}});
        EXPECT_EQ(value(12), q::Value{nullptr});
        EXPECT_EQ(value(15), q::Value{q::Binary{}});
        EXPECT_NO_THROW(sel.analyze());
    }

    TEST(Rpc, WorkerQueueAndCancellation)
    {
        namespace fs = std::filesystem;
        auto dir = fs::temp_directory_path() / ("lw-n1-" + std::to_string(platform::new_uuid().low));
        ASSERT_TRUE(fs::create_directory(dir));
        KJ_DEFER(fs::remove_all(dir));
        auto file = dir / "logweaver.db";
        daemon::SQLiteDatabase writer(dir);
        daemon::Sql(file).exec(
            "WITH RECURSIVE a(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM a WHERE i<5000) "
            "INSERT INTO events SELECT zeroblob(16),i,1,1,0,0,0,i,'','',1,1,1,'','msg','',x'',NULL,i FROM a;"
            "UPDATE database_state SET last_ingestion_id=5000");
        kj::EventLoop loop;
        kj::WaitScope wait(loop);
        Limits l;
        l.workers = 1;
        l.queue = 1;
        std::latch entered(1), release(1);
        std::atomic<bool> first = true;
        l.progressProbe = [&] {
            if (first.exchange(false)) {
                entered.count_down();
                release.wait();
            }
        };
        Pool pool(file, l);
        auto plan = q::analyze_text("time >= @1970-01-01T00:00Z AND message CONTAINS 'absent'");
        auto state = [](auto& db) -> Result { return db.database_state(); };
        auto active = pool.submit([&](auto& db) -> Result { return db.execute(plan, q::InitialRequest{10}); });
        entered.wait();
        auto queued = pool.submit(state);
        auto rejected = pool.submit(state).wait(wait);
        EXPECT_TRUE(std::holds_alternative<Failure>(rejected));
        active = nullptr;
        queued = nullptr;
        release.count_down();
        while (!pool.skipped.load())
            std::this_thread::yield();
        auto result = pool.submit(state).wait(wait);
        EXPECT_EQ(std::get<DatabaseState>(result), writer.database_state());
        EXPECT_GT(pool.interrupted.load(), 0u);
        EXPECT_EQ(pool.cancelled.load(), 1u);
        EXPECT_EQ(pool.skipped.load(), 1u);
    }
} // namespace logweaver::impl::rpc
