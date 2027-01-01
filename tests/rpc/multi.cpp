// File: tests/rpc/multi.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/rpc/service.hpp"
#include "../../src/rpc/viewer.hpp"
#include "../../src/daemon/sqlitedatabase.hpp"
#include "../../src/platform/clock.hpp"
#include "../daemon/sql.hpp"
#include "../ringbuffer/storage_fixture.hpp"
#include <gtest/gtest.h>
#include <kj/debug.h>
#include <algorithm>
#include <numeric>
#include <latch>
#include <iostream>

namespace logweaver::impl::rpc
{
    namespace
    {
        namespace fs = std::filesystem;
        using Mode = Tab::Mode;
        using Ids = std::vector<int64_t>;
        const Input all{"time >= @1970-01-01T00:00Z"};
        struct Files {
            fs::path dir = fs::temp_directory_path() / ("lw-sessions-" + std::to_string(platform::new_uuid().low));
            fs::path file = dir / "logweaver.db";
            Files() { KJ_REQUIRE(fs::create_directory(dir)); }
            ~Files() { fs::remove_all(dir); }
            DatabaseState seed(int count)
            {
                daemon::SQLiteDatabase writer(dir);
                daemon::Sql sql(file);
                auto n = std::to_string(count);
                sql.exec(("BEGIN; WITH RECURSIVE a(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM a WHERE i<" + n +
                          ") "
                          "INSERT INTO events SELECT "
                          "zeroblob(16),i,i,1,0,0,0,i,'host','app',1,2,4,'','msg','raw',x'000102',NULL,i FROM a;"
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
            l.native.max_identifiers = 5;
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

        TEST(Sessions, InterruptResumeAndReplace)
        {
            Files db, other;
            auto io = kj::setupAsyncIo();
            auto& w = io.waitScope;
            Publisher pub(db.seed(100)), different(other.seed(100));
            Server server(io, db.file, pub, small()), otherServer(io, other.file, different, small());
            auto port = server.start();
            Session a(io), b(io);
            auto initial = a.connect(port);
            EXPECT_EQ(initial, b.connect(port));
            EXPECT_TRUE(ok(b.validate(all).wait(w)));
            auto input = all;
            input.program += " AND pid=$id";
            input.types.push_back({"Id", {q::ScalarType::integer, false}});
            input.values.push_back({"id", q::Value{int64_t(1)}});
            input.navigation = "severity >= @info";
            Tab tab(input, 12, -60), sibling(all, 6, 0, q::Direction::descending);
            tab.reconnect(initial);
            sibling.reconnect(initial);
            auto queue = std::make_shared<Handoff>();
            tab.start(a, Mode::initial, queue);
            until(io, [&] { return tab.ids().size() == 3; });
            EXPECT_EQ(tab.ids(), Ids({1, 2, 3}));
            EXPECT_EQ(tab.committed(), 0u);
            auto origin = *tab.origin();
            EXPECT_EQ(origin.clock.utc_offset_minutes, -60);
            auto ev = tab.visible(a, 0, 3);
            auto bytes = b.attachment({1, 0, 3});
            sibling.start(a, Mode::initial);
            EXPECT_TRUE(ok(sibling.wait(w)));
            EXPECT_EQ(sibling.ids(), Ids({100, 99, 98, 97, 96, 95}));
            EXPECT_EQ(std::get<q::EventBatch>(ev.wait(w)).results.size(), 3u);
            EXPECT_EQ(std::get<q::AttachmentChunk>(bytes.wait(w)).data.size(), 3u);
            ASSERT_TRUE(tab.cached(initial.database_id, 2));
            a.close();
            tab.cancel();
            EXPECT_FALSE(queue->take().has_value());
            EXPECT_TRUE(ok(b.validate(all).wait(w)));
            daemon::Sql sql(db.file);
            auto insert = [&](int i) {
                auto id = std::to_string(i);
                sql.exec(("BEGIN; INSERT INTO events SELECT zeroblob(16)," + id +
                          ",1,1,0,0,0,1,'h','app',1,2,4,'','m','',x'',0," + id +
                          ";UPDATE database_state SET last_ingestion_id=" + id + ";COMMIT")
                             .c_str());
            };
            for (int i = 101; i <= 116; ++i)
                insert(i);
            EXPECT_TRUE(tab.reconnect(a.connect(port)));
            EXPECT_FALSE(tab.cached(initial.database_id, 2));
            tab.start(a, Mode::retry);
            ASSERT_TRUE(ok(tab.wait(w)));
            Ids expected(12);
            std::iota(expected.begin(), expected.end(), 1);
            EXPECT_EQ(tab.ids(), expected);
            EXPECT_EQ(tab.committed(), 12u);
            EXPECT_EQ(tab.origin()->history, 100);
            EXPECT_EQ(tab.origin()->clock.now.ns, origin.clock.now.ns);
            sql.exec("DELETE FROM events WHERE ingestion_id=13");
            tab.start(a, Mode::history);
            ASSERT_TRUE(ok(tab.wait(w)));
            EXPECT_EQ(tab.ids()[12], 14);
            tab.start(a, Mode::increment, queue);
            until(io, [&] { return tab.ids().size() == 27; });
            EXPECT_EQ(tab.acknowledged(), 100);
            EXPECT_EQ(tab.committed(), 24u);
            a.close();
            tab.cancel();
            insert(117);
            EXPECT_TRUE(tab.reconnect(a.connect(port)));
            tab.start(a, Mode::retry);
            ASSERT_TRUE(ok(tab.wait(w)));
            EXPECT_EQ(tab.acknowledged(), 100);
            tab.start(a, Mode::increment);
            ASSERT_TRUE(ok(tab.wait(w)));
            EXPECT_EQ(tab.acknowledged(), 116);
            Ids tail(16);
            std::iota(tail.begin(), tail.end(), 101);
            EXPECT_EQ(Ids(tab.ids().begin() + 24, tab.ids().end()), tail);
            tab.start(a, Mode::increment, queue);
            until(io, [&] { return tab.ids().back() == 117; });
            tab.cancel();
            EXPECT_EQ(tab.acknowledged(), 116);
            EXPECT_EQ(tab.ids().back(), 116);
            tab.start(a, Mode::retry);
            ASSERT_TRUE(ok(tab.wait(w)));
            EXPECT_EQ(tab.acknowledged(), 117);
            tab.replace(all);
            tab.start(a, Mode::initial, queue);
            until(io, [&] { return tab.ids().size() == 3; });
            tab.replace(all);
            tab.start(a, Mode::initial);
            ASSERT_TRUE(ok(tab.wait(w)));
            EXPECT_EQ(tab.ids(), expected);
            a.close();
            b.close();
            server.shutdown();
            // Model an older copy of the same database, with all readers closed.
            sql.exec("BEGIN; DELETE FROM events WHERE ingestion_id>100;"
                     "UPDATE database_state SET last_ingestion_id=100; COMMIT");
            Server restored(io, db.file, pub, small());
            auto rewound = a.connect(restored.start());
            EXPECT_EQ(rewound, initial);
            EXPECT_FALSE(tab.reconnect(rewound));
            EXPECT_TRUE(tab.ids().empty());
            EXPECT_FALSE(tab.reconnect(a.connect(otherServer.start())));
            EXPECT_FALSE(tab.origin().has_value());
            tab.start(a, Mode::initial, queue);
            until(io, [&] { return !tab.ids().empty(); });
            tab.close();
            EXPECT_TRUE(ok(a.validate(all).wait(w)));
        }

        TEST(Sessions, AdmissionAndShutdown)
        {
            Files db;
            auto io = kj::setupAsyncIo();
            auto& w = io.waitScope;
            Publisher pub(db.seed(100));
            auto l = small();
            l.queries = 1;
            l.total_queries = 2;
            l.connections = 3;
            l.observers = 1;
            l.input_bytes = 1024;
            l.nodes = 1;
            Server s(io, db.file, pub, l);
            unsigned port = s.start();
            Session a(io), b(io), c(io), d(io);
            auto initial = a.connect(port);
            b.connect(port);
            c.connect(port);
            EXPECT_THROW(d.connect(port), kj::Exception);
            EXPECT_EQ(s.metrics.refused, 1u);
            EXPECT_TRUE(limited(a.validate(Input{std::string(2000, 'a')}).wait(w)));
            Input nested = all;
            nested.types.push_back(
                {"p", {q::TupleType{{{q::ScalarType::integer, false}, {q::ScalarType::integer, false}}}, false}});
            EXPECT_TRUE(limited(a.validate(nested).wait(w)));
            auto hold = [](Block) -> kj::Promise<void> { return kj::NEVER_DONE; };
            Tab first(all, 90), second(all, 1);
            first.reconnect(initial);
            second.reconnect(initial);
            first.start(a, Mode::initial, std::make_shared<Handoff>());
            until(io, [&] { return s.metrics.drains > 0 && first.ids().size() == 3; });
            EXPECT_TRUE(limited(a.query(all, q::InitialRequest{1}, hold).wait(w)));
            second.start(b, Mode::initial, std::make_shared<Handoff>());
            until(io, [&] { return second.ids().size() == 1; });
            EXPECT_TRUE(limited(c.query(all, q::InitialRequest{1}, hold).wait(w)));
            auto bytes = s.metrics.usage.bytes.load();
            for (int i = 0; i < 30; ++i)
                EXPECT_TRUE(ok(c.validate(all).wait(w)));
            EXPECT_EQ(s.metrics.usage.bytes.load(), bytes);
            EXPECT_EQ(s.metrics.active, 2u);
            EXPECT_EQ(s.metrics.pushes, 2u);
            bool observed = false;
            auto sub = c.observe([&](auto) -> kj::Promise<void> {
                observed = true;
                return kj::NEVER_DONE;
            });
            until(io, [&] { return observed; });
            auto excess = c.observe([](auto) -> kj::Promise<void> { return kj::READY_NOW; });
            EXPECT_THROW(excess.wait(w), kj::Exception);
            s.shutdown();
            EXPECT_THROW(first.wait(w), kj::Exception);
            EXPECT_THROW(second.wait(w), kj::Exception);
            idle(s);
            s.shutdown();
            Server empty(io, db.file, pub);
            empty.start();
            empty.shutdown();
            idle(empty);
        }

        TEST(Sessions, SqlCancellationAndFairness)
        {
            Files db;
            auto io = kj::setupAsyncIo();
            auto& w = io.waitScope;
            Publisher pub(db.seed(5000));
            auto l = small();
            l.workers = 1;
            l.client_queue = 2;
            l.queue = 4;
            std::atomic<bool> arm{}, entered{}, release{};
            l.progressProbe = [&] {
                if (arm.exchange(false)) {
                    entered = true;
                    while (!release.load())
                        std::this_thread::yield();
                }
            };
            Server server(io, db.file, pub, l);
            KJ_DEFER(release = true);
            Session a(io), b(io);
            auto port = server.start();
            auto state = a.connect(port);
            b.connect(port);
            arm = true;
            Input scan{all.program + " AND message CONTAINS 'absent'"};
            auto active =
                a.query(scan, q::InitialRequest{5}, [](auto) -> kj::Promise<void> { return kj::READY_NOW; });
            until(io, [&] { return entered.load(); });
            auto queued = a.events(Ids{1, 2});
            auto attachment = a.attachment({1, 0, 2});
            until(io, [&] { return server.pool.queued == 2; });
            EXPECT_TRUE(limited(a.state().wait(w)));
            auto next = b.state();
            until(io, [&] { return server.pool.queued == 3; });
            queued = nullptr;
            attachment = nullptr;
            active = nullptr;
            until(io, [&] { return server.metrics.active == 0; });
            release = true;
            EXPECT_EQ(std::get<DatabaseState>(next.wait(w)), state);
            until(io, [&] { return server.pool.skipped == 2; });
            EXPECT_GT(server.pool.interrupted.load(), 0u);
            EXPECT_EQ(server.pool.opened.load(), 1u);
            EXPECT_EQ(server.pool.replaced.load(), 0u);
            EXPECT_EQ(std::get<DatabaseState>(a.state().wait(w)), state);
            EXPECT_EQ(server.pool.opened.load(), 1u);
            EXPECT_EQ(server.metrics.usage.bytes.load(), 0u);

            std::vector<unsigned> order;
            std::latch block(1);
            auto busy = server.pool.submit(
                [&](auto&) -> Result {
                    block.wait();
                    return std::monostate{};
                },
                5);
            until(io, [&] { return server.pool.executing == 1; });
            auto job = [&](unsigned n) {
                return server.pool.submit(
                    [&, n](auto&) -> Result {
                        order.push_back(n);
                        return std::monostate{};
                    },
                    n);
            };
            auto x = job(1), y = job(1), z = job(2), last = job(2);
            EXPECT_TRUE(limited(job(3).wait(w)));
            block.count_down();
            busy.wait(w);
            x.wait(w);
            y.wait(w);
            z.wait(w);
            last.wait(w);
            EXPECT_EQ(order, (std::vector<unsigned>{1, 2, 1, 2}));
            auto failure = server.pool.submit([](auto&) -> Result { throw std::runtime_error("test"); });
            EXPECT_TRUE(std::holds_alternative<Failure>(failure.wait(w)));
            EXPECT_EQ(std::get<DatabaseState>(a.state().wait(w)), state);
            EXPECT_EQ(server.pool.opened.load(), 2u);

            entered = false;
            release = false;
            arm = true;
            auto pending =
                a.query(scan, q::InitialRequest{1}, [](auto) -> kj::Promise<void> { return kj::READY_NOW; });
            until(io, [&] { return entered.load(); });
            auto waiting = b.state();
            until(io, [&] { return server.pool.queued == 1; });
            // Abrupt socket loss, followed by shutdown during the reconnect state read.
            auto addr = io.provider->getNetwork().parseAddress("127.0.0.1", port).wait(w);
            {
                auto dropped = addr->connect().wait(w);
                until(io, [&] { return server.metrics.connections == 3; });
            }
            until(io, [&] { return server.metrics.connections == 2; });
            auto stream = addr->connect().wait(w);
            capnp::TwoPartyClient transport(*stream);
            auto reconnect = transport.bootstrap().castAs<wire::LogReader>().getStateRequest().send();
            until(io, [&] { return server.pool.queued == 2; });
            std::jthread unblock([&] {
                while (!server.pool.stopping())
                    std::this_thread::yield();
                release = true;
            });
            server.shutdown();
            EXPECT_THROW(pending.wait(w), kj::Exception);
            EXPECT_THROW(waiting.wait(w), kj::Exception);
            EXPECT_THROW(reconnect.wait(w), kj::Exception);
            idle(server);
        }

        TEST(Sessions, CommitBoundaryWhileSqlIsBusy)
        {
            Files files;
            auto io = kj::setupAsyncIo();
            auto& w = io.waitScope;
            auto limits = small();
            limits.workers = 1;
            Pool missing(files.file, limits);
            auto state = [](auto& reader) -> Result { return reader.database_state(); };
            EXPECT_TRUE(std::holds_alternative<Failure>(missing.submit(state).wait(w)));
            auto initial = files.seed(2000);
            EXPECT_EQ(std::get<DatabaseState>(missing.submit(state).wait(w)), initial);
            Publisher pub(initial);
            std::atomic<bool> busy{}, release{};
            limits.progressProbe = [&] {
                busy = true;
                while (!release.load())
                    std::this_thread::yield();
            };
            Server server(io, files.file, pub, limits);
            KJ_DEFER(release = true);
            Session session(io);
            session.connect(server.start());
            auto scan = session.query(Input{all.program + " AND message CONTAINS 'missing'"}, q::InitialRequest{1},
                                      [](Block) -> kj::Promise<void> { return kj::READY_NOW; });
            until(io, [&] { return busy.load(); });
            auto queued = session.state();
            until(io, [&] { return server.pool.queued == 1; });
            daemon::SQLiteSettings opts;
            opts.context = &pub;
            opts.committed = [](void* context, int64_t mark) noexcept {
                auto& publisher = *static_cast<Publisher*>(context);
                publisher.publish({publisher.snapshot().database_id, mark});
            };
            daemon::SQLiteDatabase writer(files.dir, opts);
            daemon::Sql sql(files.file);
            std::array<uint64_t, 1> sizes{8192};
            std::vector<std::byte> memory(*RingBuffers::required_size(sizes)), copy(8192);
            RingBuffers rings{memory};
            ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
            ASSERT_TRUE(rings.write(0, LogEntry{.message = "while busy"}));
            auto result = rings.buffer(0)->snapshot_after({}, copy);
            ASSERT_TRUE(result);
            ASSERT_EQ(result.snapshot.validate(), RingError::none);
            sql.exec(
                "CREATE TRIGGER fail_state BEFORE UPDATE ON database_state BEGIN SELECT RAISE(ABORT,'test'); END;");
            EXPECT_THROW(writer.store(fixture::metadata.storage_uuid, 0, result.snapshot), daemon::DatabaseError);
            EXPECT_EQ(pub.snapshot(), initial);
            EXPECT_EQ(writer.database_state(), initial);
            sql.exec("DROP TRIGGER fail_state");
            writer.store(fixture::metadata.storage_uuid, 0, result.snapshot);
            EXPECT_EQ(pub.snapshot().last_ingestion_id, 2001);
            EXPECT_EQ(pub.snapshot(), writer.database_state());
            release = true;
            EXPECT_TRUE(ok(scan.wait(w)));
            EXPECT_EQ(std::get<DatabaseState>(queued.wait(w)), pub.snapshot());
        }

        TEST(Sessions, DeliveryBudgetsAndLargeEvents)
        {
            Files db;
            auto io = kj::setupAsyncIo();
            auto& w = io.waitScope;
            Publisher pub(db.seed(10));
            auto l = small();
            l.single_bytes = 5 * mib;
            l.client_bytes = 24 * mib;
            l.total_bytes = 32 * mib;
            Server s(io, db.file, pub, l);
            unsigned port = s.start();
            Session other(io);
            other.connect(port);
            auto addr = io.provider->getNetwork().parseAddress("127.0.0.1", port).wait(w);
            auto stream = addr->connect().wait(w);
            capnp::TwoPartyClient transport(*stream);
            auto reader = transport.bootstrap().castAs<wire::LogReader>();
            auto load = [&] {
                auto request = reader.getEventsRequest();
                request.initIds(1).set(0, 1);
                return request.send().wait(w);
            };
            {
                auto first = load();
                ASSERT_TRUE(first.getResult().isEvents());
                EXPECT_EQ(s.metrics.usage.ordinary.load(), 1u);
                EXPECT_GT(s.metrics.usage.bytes.load(), 15 * mib);
                EXPECT_TRUE(load().getResult().isError());
                auto held = first.getDelivery();
                EXPECT_TRUE(ok(other.validate(all).wait(w)));
                EXPECT_TRUE(std::holds_alternative<q::EventBatch>(other.events(Ids{1}).wait(w)));
            }
            until(io, [&] { return s.metrics.usage.bytes == 0; });
            EXPECT_LE(s.metrics.usage.peak.load(), l.total_bytes);
            // A second server limits all connections together.
            l.total_bytes = 24 * mib;
            Server global(io, db.file, pub, l);
            auto gport = global.start();
            auto secondAddr = io.provider->getNetwork().parseAddress("127.0.0.1", gport).wait(w);
            auto secondSocket = secondAddr->connect().wait(w);
            capnp::TwoPartyClient second(*secondSocket);
            auto remote = second.bootstrap().castAs<wire::LogReader>();
            Session peer(io);
            peer.connect(gport);
            {
                auto request = remote.getEventsRequest();
                request.initIds(1).set(0, 1);
                auto response = request.send().wait(w);
                ASSERT_TRUE(response.getResult().isEvents());
                EXPECT_TRUE(limited(peer.events(Ids{1}).wait(w)));
                EXPECT_TRUE(ok(peer.validate(all).wait(w)));
            }
            until(io, [&] { return global.metrics.usage.bytes == 0; });
            daemon::Sql sql(db.file);
            auto size = [&](uint64_t length) {
                sql.exec(("UPDATE events SET message=printf('%.*c'," + std::to_string(length) +
                          ",'x') WHERE ingestion_id=1")
                             .c_str());
            };
            // Four short non-message Data fields (including one empty tag).
            auto overhead = 8 * (capnp::sizeInWords<wire::EventsResult>() + 1 + capnp::sizeInWords<wire::Slot>() +
                                 capnp::sizeInWords<wire::Event>() + capnp::sizeInWords<wire::Uuid>() +
                                 capnp::sizeInWords<wire::Offset>() + 3);
            size(l.single_bytes - overhead);
            auto big = other.events(Ids{1}).wait(w);
            ASSERT_TRUE(std::holds_alternative<q::EventBatch>(big));
            EXPECT_EQ(std::get<q::EventBatch>(big).results[0].event->message.size(), l.single_bytes - overhead);
            EXPECT_TRUE(limited(other.events(Ids{1, 2}).wait(w)));
            size(l.single_bytes - overhead + 1);
            EXPECT_TRUE(limited(other.events(Ids{1}).wait(w)));
            size(l.single_bytes + 1);
            EXPECT_TRUE(limited(other.events(Ids{1}).wait(w)));
            auto invalid = l;
            invalid.total_bytes = UINT64_MAX;
            EXPECT_THROW(Pool(db.file, invalid), std::invalid_argument);
            invalid = l;
            invalid.block = 65537;
            EXPECT_THROW(Pool(db.file, invalid), std::invalid_argument);
        }

        using Timer = std::chrono::steady_clock;
        double micros(Timer::time_point t)
        {
            return std::chrono::duration<double, std::micro>(Timer::now() - t).count();
        }

        TEST(Sessions, CommittedStateAndWriterProgress)
        {
            for (int mode = 0; mode < 4; ++mode) {
                Files files;
                auto io = kj::setupAsyncIo();
                auto& w = io.waitScope;
                auto initial = files.seed(3000);
                daemon::Sql inspect(files.file);
                Publisher pub(initial);
                auto l = small();
                l.total_queries = 2;
                l.block = 64;
                l.native.max_identifiers = 128;
                Server server(io, files.file, pub, l);
                auto port = server.start();
                Session a(io), b(io), c(io);
                Tab first(all, 2000), second(all, 2000);
                auto gate = kj::newPromiseAndFulfiller<void>();
                kj::Promise<void> slow = nullptr, fast = nullptr;
                Ids delayed, updates;
                if (mode) {
                    a.connect(port);
                    b.connect(port);
                    c.connect(port);
                    first.reconnect(initial);
                    second.reconnect(initial);
                    if (mode == 3) {
                        first.start(a, Mode::initial, std::make_shared<Handoff>());
                        second.start(b, Mode::initial, std::make_shared<Handoff>());
                        slow = c.observe([&](DatabaseState state) -> kj::Promise<void> {
                            delayed.push_back(state.last_ingestion_id);
                            if (delayed.size() == 1)
                                return kj::mv(gate.promise);
                            return kj::READY_NOW;
                        });
                        until(io, [&] {
                            return !first.ids().empty() && !second.ids().empty() && delayed.size() == 1 &&
                                   server.metrics.drains >= 2;
                        });
                        EXPECT_TRUE(limited(c.query(all, q::InitialRequest{1}, [](Block) -> kj::Promise<void> {
                                                 return kj::READY_NOW;
                                             }).wait(w)));
                    }
                }
                constexpr int commits = 128, batch = 8;
                std::atomic<bool> done{};
                std::exception_ptr failure;
                std::vector<double> latency;
                double elapsed{}, publish{}, delivery{};
                uintmax_t wal{};
                std::atomic<int64_t> finalTime{};
                auto held = server.metrics.usage.bytes.load();
                std::jthread writer([&] {
                    try {
                        struct Target {
                            Publisher& pub;
                            Uuid id;
                            std::atomic<int64_t>& last;
                            double& publish;
                        } target{pub, initial.database_id, finalTime, publish};
                        daemon::SQLiteSettings settings;
                        settings.context = &target;
                        settings.committed = [](void* ptr, int64_t watermark) noexcept {
                            auto& to = *static_cast<Target*>(ptr);
                            auto begin = Timer::now();
                            to.last = begin.time_since_epoch().count();
                            to.pub.publish({to.id, watermark});
                            to.publish += micros(begin);
                        };
                        daemon::SQLiteDatabase store(files.dir, settings);
                        std::array<uint64_t, 1> sizes{8192};
                        std::vector<std::byte> memory(*RingBuffers::required_size(sizes)), copy(8192);
                        auto start = Timer::now();
                        for (int i = 0; i < commits; ++i) {
                            RingBuffers rings{memory};
                            KJ_REQUIRE(rings.initialize(sizes, fixture::metadata) == RingError::none);
                            fixture::counter(memory, i * batch);
                            for (int j = 0; j < batch; ++j) {
                                auto result = rings.write(0, LogEntry{.message = "writer"});
                                KJ_REQUIRE(bool(result));
                            }
                            auto result = rings.buffer(0)->snapshot_after({}, copy);
                            KJ_REQUIRE(bool(result));
                            KJ_REQUIRE(result.snapshot.validate() == RingError::none &&
                                       result.snapshot.size() == batch);
                            auto t = Timer::now();
                            store.store(fixture::metadata.storage_uuid, 0, result.snapshot);
                            latency.push_back(micros(t));
                            auto state = store.database_state();
                            KJ_REQUIRE(state.last_ingestion_id == 3000 + (i + 1) * batch);
                            KJ_REQUIRE(pub.snapshot() == state);
                            wal = std::max(wal, fs::file_size(files.dir / "logweaver.db-wal"));
                        }
                        elapsed = micros(start);
                    } catch (...) {
                        failure = std::current_exception();
                    }
                    done = true;
                });
                unsigned rounds = 0;
                if (mode) {
                    fast = c.observe([&](DatabaseState x) -> kj::Promise<void> {
                        updates.push_back(x.last_ingestion_id);
                        if (x.last_ingestion_id == 3000 + commits * batch)
                            delivery = micros(Timer::time_point(Timer::duration(finalTime.load())));
                        return kj::READY_NOW;
                    });
                    do {
                        if (mode < 3) {
                            first.replace(all);
                            first.start(a, Mode::initial);
                            if (mode == 2) {
                                second.replace(all);
                                second.start(b, Mode::initial);
                            }
                        }
                        auto ev = c.events(Ids{1, 2, 3, 4});
                        auto att = b.attachment({1, 0, 3});
                        ASSERT_TRUE(std::holds_alternative<q::EventBatch>(ev.wait(w)));
                        ASSERT_TRUE(std::holds_alternative<q::AttachmentChunk>(att.wait(w)));
                        if (mode < 3) {
                            ASSERT_TRUE(ok(first.wait(w)));
                            if (mode == 2)
                                ASSERT_TRUE(ok(second.wait(w)));
                            auto delta =
                                c.query(all, q::IncrementRequest{*first.origin(), 100, first.origin()->history},
                                        [](Block) -> kj::Promise<void> { return kj::READY_NOW; });
                            ASSERT_TRUE(ok(delta.wait(w)));
                        }
                        ++rounds;
                    } while (!done);
                }
                writer.join();
                if (failure)
                    std::rethrow_exception(failure);
                auto last = pub.snapshot();
                EXPECT_EQ(last.last_ingestion_id, 3000 + commits * batch);
                EXPECT_EQ(inspect.scalar("PRAGMA integrity_check"), "ok");
                EXPECT_EQ(inspect.scalar(
                              "SELECT count(*) FROM events WHERE counter=ingestion_id-3000 AND message='writer'"),
                          std::to_string(commits * batch));
                if (mode)
                    until(io, [&] { return !updates.empty() && updates.back() == last.last_ingestion_id; });
                if (mode == 3) {
                    EXPECT_EQ(delayed, Ids{3000});
                    until(io, [&] { return server.metrics.usage.bytes.load() == held + 4096; });
                    EXPECT_EQ(first.ids().size(), 64u);
                    EXPECT_EQ(second.ids().size(), 64u);
                    gate.fulfiller->fulfill();
                    until(io, [&] { return delayed.size() == 2; });
                    EXPECT_EQ(delayed.back(), last.last_ingestion_id);
                    first.cancel();
                    a.close();
                    EXPECT_EQ(a.connect(port), last);
                    second.cancel();
                    fast = nullptr;
                    slow = nullptr;
                    until(io, [&] { return server.metrics.usage.observers == 0; });
                    bool failed = false;
                    auto broken = c.observe([&](DatabaseState) -> kj::Promise<void> {
                        failed = true;
                        KJ_FAIL_REQUIRE("observer failure");
                    });
                    until(io, [&] { return failed; });
                    until(io, [&] { return server.metrics.usage.observers == 0; });
                }
                std::sort(latency.begin(), latency.end());
                std::cout << "writer " << mode << " " << commits * batch * 1e6 / elapsed << " " << latency[64]
                          << " " << latency[121] << " " << latency.back() << " " << publish / commits << " "
                          << delivery << " " << wal << " " << rounds << " " << held << " "
                          << inspect.scalar("PRAGMA wal_checkpoint(PASSIVE)") << std::endl;
            }
        }
    } // namespace
} // namespace logweaver::impl::rpc
