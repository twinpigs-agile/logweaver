// File: tests/rpc/server.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "service.hpp"
#include "../../src/daemon/sqlitedatabase.hpp"
#include "../daemon/sql.hpp"
#include <capnp/rpc-twoparty.h>
#include <iostream>

using namespace logweaver::impl;
namespace fs = std::filesystem;

void seed(const fs::path& dir, int count, bool test)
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
    if (test)
        limits.native.max_identifiers = 5;
    seed(root / "first", rows, test);
    auto io = kj::setupAsyncIo();
    auto addr = io.provider->getNetwork().parseAddress("127.0.0.1", 0).wait(io.waitScope);
    auto listener = addr->listen();
    std::cout << listener->getPort() << std::endl;
    for (int i = 0; i < (test ? 3 : 1); ++i) {
        auto dir = root / (i == 2 ? "second" : "first");
        if (i == 2)
            seed(dir, rows, test);
        rpc::Metrics m;
        rpc::Pool pool(dir / "logweaver.db", limits);
        {
            auto stream = listener->accept().wait(io.waitScope);
            capnp::TwoPartyServer server(rpc::service(pool, io.provider->getTimer(), m));
            server.accept(*stream).wait(io.waitScope);
        }
        // Let disconnect releases run before destroying the pool.
        kj::evalLater([] {}).wait(io.waitScope);
        std::cout << "session " << i << " pushes " << m.pushes << " drains " << m.drains << " finish " << m.finished
                  << " aborted " << m.aborted << " active " << m.active << " observers " << m.observers
                  << " interrupted " << pool.interrupted.load() << std::endl;
        if (m.active || m.observers)
            return 3;
    }
    return 0;
} catch (const kj::Exception& e) {
    std::cerr << e.getDescription().cStr() << std::endl;
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return 1;
}
