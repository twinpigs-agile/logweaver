// File: tests/rpc/support.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "../../src/rpc/service.hpp"
#include "../../src/rpc/viewer.hpp"
#include "../../src/daemon/sqlitedatabase.hpp"
#include "../../src/platform/clock.hpp"
#include "../daemon/sql.hpp"
#include <gtest/gtest.h>
#include <kj/debug.h>

namespace logweaver::impl::rpc
{
    namespace
    {
        namespace fs = std::filesystem;
        using Mode = Tab::Mode;
        using Range = Tab::Range;
        using Ids = std::vector<int64_t>;
        Ids identifiers(std::span<const q::EventIndexEntry> entries)
        {
            Ids ids;
            ids.reserve(entries.size());
            for (auto entry : entries)
                ids.push_back(entry.ingestion_id);
            return ids;
        }
        const Input all{"time >= @1970-01-01T00:00Z"};
        struct Files {
            fs::path dir =
                fs::temp_directory_path() / ("lw-sessions-" + std::to_string(platform::new_uuid().low));
            fs::path file = dir / "logweaver.db";
            Files() { KJ_REQUIRE(fs::create_directory(dir)); }
            ~Files() { fs::remove_all(dir); }
            DatabaseState seed(int count, bool benchmark = false)
            {
                daemon::SQLiteDatabase writer(dir);
                daemon::Sql sql(file);
                auto n = std::to_string(count);
                const std::string message = benchmark ? "printf('%048d',i)" : "'msg'";
                sql.exec(("BEGIN; WITH RECURSIVE a(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM a WHERE i<" + n +
                          ") "
                          "INSERT INTO events SELECT "
                          "zeroblob(16),i,i,1,0,0,0,i,'host','app',1,2,4,''," +
                          message +
                          ",'raw',x'000102',NULL,i FROM a;"
                          "UPDATE database_state SET last_ingestion_id=" +
                          n + "; COMMIT;")
                             .c_str());
                return writer.database_state();
            }
        };
        template <class F> void until(kj::AsyncIoContext& io, F done)
        {
            auto end = std::chrono::steady_clock::now() + std::chrono::seconds(12);
            while (!done()) {
                KJ_REQUIRE(std::chrono::steady_clock::now() < end, "Condition timed out");
                io.provider->getTimer().afterDelay(kj::MILLISECONDS).wait(io.waitScope);
            }
        }
        bool ok(const Result& r)
        {
            return std::holds_alternative<std::monostate>(r);
        }
        bool limited(const Result& r)
        {
            auto f = std::get_if<Failure>(&r);
            return f && f->kind == Kind::LIMIT;
        }
        Limits small()
        {
            Limits l;
            l.block = 3;
            l.native.max_entries = 5;
            l.pushes = 2;
            return l;
        }
        void idle(Server& server)
        {
            EXPECT_EQ(server.metrics.active, 0u);
            EXPECT_EQ(server.metrics.connections, 0u);
            EXPECT_EQ(server.metrics.usage.observers.load(), 0u);
            EXPECT_EQ(server.metrics.usage.bytes.load(), 0u);
            EXPECT_EQ(server.pool.queued.load(), 0u);
            EXPECT_EQ(server.pool.executing.load(), 0u);
        }

    } // namespace
} // namespace logweaver::impl::rpc
