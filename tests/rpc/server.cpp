// File: tests/rpc/server.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/rpc/service.hpp"
#include "../../src/daemon/sqlitedatabase.hpp"
#include "../daemon/sql.hpp"
#include <capnp/rpc-twoparty.h>
#include <iostream>
#include <fstream>
#ifdef __linux__
#include <sys/resource.h>
#endif

using namespace logweaver::impl;
namespace fs = std::filesystem;

void seed(const fs::path& dir, int count, bool test, bool mixed = false)
{
    if (!fs::create_directory(dir))
        throw std::runtime_error("Fixture must be new");
    daemon::SQLiteDatabase writer(dir);
    daemon::Sql db(dir / "logweaver.db");
    std::string insert = "BEGIN; WITH RECURSIVE seq(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM seq WHERE i<" +
                         std::to_string(count) + R"()
 INSERT INTO events SELECT x'0123456789abcdef0123456789abcdef',i,i,1,i,1,i,i+1,'host','app',23,24,i%8,'net',
 CASE WHEN i=2 THEN 'a'||char(0)||'b' ELSE printf('%048d',i) END,'raw',
 CASE WHEN i=1 THEN zeroblob(1048576) WHEN i=2 THEN x'010002' ELSE x'' END,
 CASE WHEN i=1 THEN 0 WHEN i=2 THEN NULL ELSE -60 END,i FROM seq;
 UPDATE database_state SET last_ingestion_id=(SELECT max(ingestion_id) FROM events); COMMIT;)";
    if (mixed) {
        auto field = insert.find("printf('%048d',i)");
        insert.replace(field, std::string_view("printf('%048d',i)").size(),
                       "printf('%0*d',CASE WHEN i%200=0 THEN 8192 WHEN i%10=0 THEN 1024 ELSE 80 END,i)");
    }
    db.exec(insert.c_str());
    if (test)
        db.exec("DELETE FROM events WHERE ingestion_id=3; UPDATE events SET message=printf('%.*c',1100000,'x') "
                "WHERE ingestion_id=4");
}

int main(int argc, char** argv)
try {
    if (argc != 5)
        return 2;
    fs::path root = argv[1];
    int rows = std::stoi(argv[2]);
    rpc::Limits limits;
    limits.block = std::stoul(argv[3]);
    bool test = std::string_view(argv[4]) == "test";
    limits.queries = 2;
    if (std::string_view(argv[4]).ends_with("-2"))
        limits.pushes = 2;
    if (test)
        limits.native.max_entries = 5;
    seed(root / "first", rows, test || std::string_view(argv[4]) == "python",
         std::string_view(argv[4]).starts_with("series-mixed"));
#ifdef __linux__
    auto cpu = [](const rusage& r) {
        return (r.ru_utime.tv_sec + r.ru_stime.tv_sec) * 1000000LL + r.ru_utime.tv_usec + r.ru_stime.tv_usec;
    };
    auto begin = std::chrono::steady_clock::now();
    rusage baseline{};
    getrusage(RUSAGE_SELF, &baseline);
#endif
    auto io = kj::setupAsyncIo();
    auto path = root / "first" / "logweaver.db";
    if (std::string_view(argv[4]) == "python")
        daemon::Sql(path).exec("UPDATE events SET utc_ns=CASE ingestion_id WHEN 1 THEN -9223372036854775808 "
                               "WHEN 2 THEN 0 WHEN 5 THEN -1 WHEN 6 THEN 9223372036854775807 ELSE utc_ns END");
    rpc::Publisher state(query::SQLiteQueryExecutor(path).database_state());
    rpc::Server server(io, path, state, limits);
    std::optional<rpc::Publisher> secondState;
    std::optional<rpc::Server> second;
    if (test) {
        seed(root / "second", rows, true);
        auto other = root / "second" / "logweaver.db";
        secondState.emplace(query::SQLiteQueryExecutor(other).database_state());
        second.emplace(io, other, *secondState, limits);
        std::ofstream(root / "second.port") << second->start();
        // The external fixture writer explicitly reads state after each commit.
        server.metrics.mirrorState = &state;
    }
    auto& m = server.metrics;
    auto done = kj::newPromiseAndFulfiller<void>();
    auto disconnected = [&] {
        if (m.sessions >= (test ? 2u : 1u) && !m.connections &&
            (!second || (second->metrics.sessions && !second->metrics.connections)))
            done.fulfiller->fulfill();
    };
    KJ_DEFER({
        m.disconnected = {};
        if (second)
            second->metrics.disconnected = {};
    });
    m.disconnected = disconnected;
    if (second)
        second->metrics.disconnected = disconnected;
    std::cout << server.start() << std::endl;
    done.promise.wait(io.waitScope);
    if (second)
        second->shutdown();
    server.shutdown();
    kj::evalLater([] {}).wait(io.waitScope);
    std::cout << "sessions " << m.sessions << " pushes " << m.pushes << " drains " << m.drains << " finish "
              << m.finished << " aborted " << m.aborted << " peak " << m.usage.peak.load() << " jobs "
              << server.pool.dispatched.load() << " wait_ns " << server.pool.wait_ns.load() << " interrupted "
              << server.pool.interrupted.load() << std::endl;
#ifdef __linux__
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    std::cout
        << "server_kib " << usage.ru_maxrss << " cpu_us " << cpu(usage) - cpu(baseline) << " wall_us "
        << std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begin).count()
        << std::endl;
#endif
    if (m.usage.bytes || m.usage.queries || m.usage.observers || server.pool.executing || server.pool.queued)
        return 3;
    return 0;
} catch (const kj::Exception& e) {
    std::cerr << e.getDescription().cStr() << std::endl;
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return 1;
}
