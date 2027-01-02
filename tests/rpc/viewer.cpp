// File: tests/rpc/viewer.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "support.hpp"
#include "../../src/viewer/chronologicalindex.hpp"
#include "../../src/daemon/queryservice.hpp"
#include <algorithm>
#include <iostream>
#include <latch>
#include <numeric>

namespace logweaver::impl::rpc
{
    namespace
    {
        using namespace std::chrono_literals;
        constexpr auto history = Range::history, arrivals = Range::arrivals;

        struct View {
            Files db;
            kj::AsyncIoContext io = kj::setupAsyncIo();
            kj::WaitScope& w = io.waitScope;
            DatabaseState state;
            Publisher pub;
            Server server;
            Session session{io};
            unsigned port;
            explicit View(int count, Limits l = small())
                : state(db.seed(count)), pub(state), server(io, db.file, pub, l), port(server.start())
            {
                EXPECT_EQ(session.connect(port), state);
            }
            void sql(const std::string& text) { daemon::Sql(db.file).exec(text.c_str()); }
            void add(int count)
            {
                auto first = std::to_string(state.last_ingestion_id + 1);
                auto last = std::to_string(state.last_ingestion_id + count);
                sql("BEGIN;WITH RECURSIVE a(i) AS (VALUES(" + first + ") UNION ALL SELECT i+1 FROM a WHERE i<" +
                    last +
                    ") INSERT INTO events SELECT zeroblob(16),i,i,1,0,0,0,i,'host','app',1,2,4,'','new',"
                    "'raw',x'000102',NULL,i FROM a;UPDATE database_state SET last_ingestion_id=" +
                    last + ";COMMIT");
                state.last_ingestion_id += count;
                pub.publish(state);
            }
            void page(Tab& tab, Mode mode)
            {
                tab.start(session, mode);
                KJ_REQUIRE(ok(tab.wait(w, mode == Mode::increment || mode == Mode::retry_increment ? arrivals
                                                                                                   : history)));
            }
            void block(Tab& tab, Mode mode, Range r)
            {
                tab.start(session, mode, std::make_shared<Handoff>());
                until(io, [&] { return tab.entries(r).size() > tab.committed(r); });
            }
        };

        TEST(Viewer, PresentOnlyCommittedRanges)
        {
            View v(9);
            v.sql("UPDATE events SET utc_ns=20-ingestion_id");
            Tab t(all, 6);
            t.reconnect(v.state);
            viewer::ChronologicalIndex index(v.state.database_id);
            size_t previousHistory{}, previousArrivals{};
            auto deliver = [&](Range range) {
                auto& previous = range == history ? previousHistory : previousArrivals;
                const auto accepted = t.committed(range);
                const auto page = std::span(t.entries(range)).subspan(previous, accepted - previous);
                const auto added = index.insert_copy(page);
                previous = accepted;
                return added;
            };

            v.block(t, Mode::initial, history);
            EXPECT_EQ(deliver(history), 0u);
            v.add(2);
            v.sql("UPDATE events SET utc_ns=CASE ingestion_id WHEN 10 THEN 15 ELSE 12 END WHERE ingestion_id>9");
            v.page(t, Mode::increment);
            EXPECT_EQ(deliver(arrivals), 2u);
            EXPECT_TRUE(t.gap());
            t.cancel(history);
            EXPECT_EQ(deliver(history), 0u);
            ASSERT_EQ(index.size(), 2u);
            v.page(t, Mode::retry_history);
            EXPECT_EQ(deliver(history), 6u);
            EXPECT_EQ(deliver(history), 0u);
            EXPECT_TRUE(t.gap());
            v.page(t, Mode::history);
            EXPECT_EQ(deliver(history), 3u);
            EXPECT_FALSE(t.gap());
            EXPECT_EQ(t.acknowledged(), 11);
            EXPECT_EQ(identifiers(t.entries()), Ids({1, 2, 3, 4, 5, 6, 7, 8, 9}));
            EXPECT_EQ(identifiers(t.entries(arrivals)), Ids({10, 11}));
            std::vector<q::EventIndexEntry> rows(index.size());
            index.copy(0, rows);
            EXPECT_EQ(identifiers(rows), Ids({9, 8, 11, 7, 6, 5, 10, 4, 3, 2, 1}));
            EXPECT_EQ(v.server.metrics.eventCalls, 0u);
        }

        TEST(Viewer, OriginalTimestampsSurviveDeliveryAndRetention)
        {
            using Entries = std::vector<q::EventIndexEntry>;
            const Input full{"time >= @1677-09-21T00:12:43.145224192Z"};
            View v(7);
            v.sql("UPDATE events SET utc_ns=CASE ingestion_id WHEN 1 THEN 1100 WHEN 2 THEN 1300 "
                  "WHEN 3 THEN 1500 WHEN 4 THEN 1200 WHEN 5 THEN 1600 ELSE 9223372036854775807 END");
            const Entries original{{1, {1100}}, {2, {1300}}, {3, {1500}}, {4, {1200}},
                                   {5, {1600}}, {6, {INT64_MAX}}, {7, {INT64_MAX}}};
            Tab t(full, 7), reverse(full, 7, 0, q::Direction::descending);
            t.reconnect(v.state);
            reverse.reconnect(v.state);
            v.page(t, Mode::initial);
            v.page(reverse, Mode::initial);
            EXPECT_EQ(t.entries(), original);
            EXPECT_EQ(reverse.entries(), Entries(original.rbegin(), original.rend()));
            EXPECT_EQ(v.server.metrics.eventCalls, 0u);
            v.add(4);
            v.sql("UPDATE events SET utc_ns=CASE ingestion_id WHEN 8 THEN -9223372036854775808 "
                  "WHEN 9 THEN 0 ELSE -1 END WHERE ingestion_id>7");
            v.page(t, Mode::increment);
            EXPECT_EQ(t.entries(arrivals), (Entries{{8, {INT64_MIN}}, {9, {0}}, {10, {-1}}, {11, {-1}}}));
            EXPECT_EQ(t.acknowledged(), 11);
            for (auto range : {history, arrivals}) {
                const auto& index = t.entries(range);
                auto view = t.visible(v.session, range, 0, index.size()).wait(v.w);
                auto& results = std::get<q::EventBatch>(view.result).results;
                ASSERT_EQ(results.size(), index.size());
                for (size_t i = 0; i < index.size(); ++i) {
                    ASSERT_TRUE(results[i].event);
                    EXPECT_EQ(results[i].event->time, index[i].time);
                    EXPECT_EQ(results[i].event->ingestion_id, index[i].ingestion_id);
                }
            }
            v.sql("DELETE FROM events WHERE ingestion_id=4");
            auto missing = reverse.visible(v.session, history, 3, 1).wait(v.w);
            EXPECT_FALSE(std::get<q::EventBatch>(missing.result).results.front().event);
            EXPECT_EQ(reverse.entries()[3], original[3]);
            ASSERT_TRUE(t.cached(v.state.database_id, 4));
            EXPECT_EQ(t.cached(v.state.database_id, 4)->time.ns, 1200);
        }

        TEST(Viewer, IndexReservation)
        {
            auto limits = small();
            EXPECT_EQ(queryPayloadBytes(Limits{}), 16ull * (8192 + 4096 * 19));
            EXPECT_EQ(queryPayloadBytes(limits), 16ull * (5 + 3 * 7));
            View v(10, limits);
            Tab t(all, 10);
            t.reconnect(v.state);
            auto queue = std::make_shared<Handoff>();
            t.start(v.session, Mode::initial, queue);
            until(v.io, [&] { return t.entries().size() == 3; });
            auto batch = queue->take();
            ASSERT_TRUE(batch);
            EXPECT_EQ(*batch, t.entries());
            EXPECT_EQ(batch->front().time.ns, 1);
            auto charge = v.server.metrics.usage.bytes.load();
            EXPECT_GE(charge, 8192 + queryPayloadBytes(limits));
            t.cancel();
            until(v.io, [&] { return v.server.metrics.usage.bytes == 0; });
            limits.client_bytes = charge - 1;
            Publisher publication(v.state);
            Server tight(v.io, v.db.file, publication, limits);
            Session client(v.io);
            client.connect(tight.start());
            EXPECT_TRUE(limited(client.query(all, q::InitialRequest{10}, [](Block) -> kj::Promise<void> {
                return kj::READY_NOW;
            }).wait(v.w)));
            EXPECT_EQ(tight.metrics.usage.bytes.load(), 0u);
        }

        TEST(Viewer, IndependentPagesAndRefresh)
        {
            View v(18);
            Tab t(all, 6, 90);
            t.reconnect(v.state);
            v.block(t, Mode::initial, history);
            ASSERT_TRUE(t.origin());
            auto now = t.origin()->clock.now.ns;
            EXPECT_TRUE(t.gap());
            EXPECT_EQ(t.acknowledged(), 18);
            EXPECT_FALSE(t.refreshDue());
            auto time = Tab::Clock::time_point{};
            v.add(4);
            t.notify(v.state, time);
            v.add(4);
            t.notify(v.state, time + 70ms);
            EXPECT_EQ(t.refreshDue(), time + 500ms);
            EXPECT_FALSE(t.refresh(v.session, false, time + 499ms));
            ASSERT_TRUE(t.refresh(v.session, false, time + 500ms));
            EXPECT_FALSE(t.refresh(v.session, true));
            ASSERT_TRUE(ok(t.wait(v.w, arrivals)));
            EXPECT_EQ(identifiers(t.entries(arrivals)), Ids({19, 20, 21, 22, 23, 24}));
            EXPECT_EQ(t.status(arrivals), q::PageStatus::more_pages);
            EXPECT_EQ(t.pendingUpper(), 26);
            EXPECT_EQ(t.acknowledged(), 18);
            EXPECT_EQ(t.remaining(history), 3u);
            t.cancel(history);
            EXPECT_TRUE(t.interrupted(history));
            v.block(t, Mode::increment, arrivals);
            v.add(2);
            t.notify(v.state, time + 520ms);
            EXPECT_FALSE(t.refreshDue());
            v.page(t, Mode::retry_history);
            EXPECT_EQ(identifiers(t.entries()), Ids({1, 2, 3, 4, 5, 6}));
            EXPECT_EQ(t.pendingUpper(), 26);
            EXPECT_TRUE(t.canLoadHistory());
            EXPECT_TRUE(t.active(arrivals));
            t.cancel(arrivals);
            EXPECT_EQ(t.entries(arrivals).back().ingestion_id, 24);
            EXPECT_EQ(t.acknowledged(), 18);
            v.page(t, Mode::history);
            EXPECT_EQ(t.entries().back().ingestion_id, 12);
            EXPECT_TRUE(t.gap());
            EXPECT_THROW(t.joined(12), kj::Exception);
            v.page(t, Mode::retry_increment);
            EXPECT_EQ(t.acknowledged(), 26);
            EXPECT_EQ(t.refreshDue(), time + 1020ms);
            ASSERT_TRUE(t.refresh(v.session, true, time + 521ms));
            ASSERT_TRUE(ok(t.wait(v.w, arrivals)));
            EXPECT_EQ(t.acknowledged(), 28);
            EXPECT_FALSE(t.pendingUpper());
            EXPECT_FALSE(t.refreshDue());
            v.page(t, Mode::history);
            EXPECT_FALSE(t.gap());
            EXPECT_FALSE(t.canLoadHistory());
            EXPECT_EQ(t.committed(), 18u);
            EXPECT_EQ(t.committed(arrivals), 10u);
            for (size_t i = 0; i < 28; ++i)
                EXPECT_EQ(t.joined(i), i + 1);
            EXPECT_EQ(t.origin()->clock.now.ns, now);
            EXPECT_EQ(t.origin()->clock.utc_offset_minutes, 90);
            EXPECT_EQ(t.origin()->history, 18);
        }

        TEST(Viewer, SustainedAutomaticRefresh)
        {
            View v(1);
            Tab t(all, 12);
            t.reconnect(v.state);
            v.page(t, Mode::initial);
            auto time = Tab::Clock::time_point{};
            for (int cycle = 0; cycle < 4; ++cycle) {
                for (int i = 0; i < 5; ++i) {
                    v.add(1);
                    t.notify(v.state, time + i * 100ms);
                    EXPECT_EQ(t.refreshDue(), time + 500ms);
                }
                EXPECT_FALSE(t.refresh(v.session, false, time + 499ms));
                time += 500ms;
                ASSERT_TRUE(t.refresh(v.session, false, time));
                EXPECT_FALSE(t.refreshDue());
                EXPECT_FALSE(t.refresh(v.session, true, time));
                ASSERT_TRUE(ok(t.wait(v.w, arrivals)));
                EXPECT_EQ(t.acknowledged(), v.state.last_ingestion_id);
                EXPECT_FALSE(t.refreshDue());
            }
            EXPECT_EQ(t.committed(arrivals), 20u);
            t.notify(v.state, time + 1s);
            EXPECT_FALSE(t.refreshDue());
            EXPECT_FALSE(t.refresh(v.session, false, time + 1h));
        }

        TEST(Viewer, NotificationBeforeFirstResponse)
        {
            // Hold the SQLite scan after it has taken its snapshot. A commit
            // can now reach the tab before the response carrying that bound.
            auto limits = small();
            std::atomic<bool> arm{}, entered{};
            std::latch release(1);
            limits.progressProbe = [&] {
                if (arm.exchange(false)) {
                    entered = true;
                    release.wait();
                }
            };
            View v(1, limits);
            Tab t({all.program + " AND message CONTAINS 'absent'"}, 6, 0, q::Direction::ascending,
                  std::make_shared<EventCache>(), 80ms);
            t.reconnect(v.state);
            v.page(t, Mode::initial);
            auto time = Tab::Clock::time_point{};
            v.add(2000);
            t.notify(v.state, time);
            ASSERT_EQ(t.refreshDue(), time + 80ms);
            auto start = time + 120ms;
            {
                KJ_DEFER(release.count_down());
                arm = true;
                ASSERT_TRUE(t.refresh(v.session, false, start));
                until(v.io, [&] { return entered.load(); });
                EXPECT_FALSE(t.pendingUpper());
                v.add(1);
                t.notify(v.state, start + 1ms);
                v.add(1);
                t.notify(v.state, start + 2ms);
                EXPECT_FALSE(t.refreshDue());
                EXPECT_FALSE(t.refresh(v.session, false, start + 2ms));
            }
            ASSERT_TRUE(ok(t.wait(v.w, arrivals)));
            EXPECT_EQ(t.acknowledged(), 2001);
            ASSERT_EQ(t.refreshDue(), start + 80ms);
            EXPECT_FALSE(t.refresh(v.session, false, start + 79ms));
            ASSERT_TRUE(t.refresh(v.session, false, start + 80ms));
            ASSERT_TRUE(ok(t.wait(v.w, arrivals)));
            EXPECT_EQ(t.acknowledged(), 2003);
            EXPECT_FALSE(t.refreshDue());
        }

        TEST(Viewer, DescendingSparseAndEmpty)
        {
            View v(12);
            v.sql("DELETE FROM events WHERE ingestion_id IN (3,8,10); UPDATE events SET pid=2 WHERE "
                  "ingestion_id=11");
            Tab t({all.program + " AND pid=1"}, 4, 0, q::Direction::descending);
            t.reconnect(v.state);
            v.page(t, Mode::initial);
            EXPECT_EQ(identifiers(t.entries()), Ids({12, 9, 7, 6}));
            EXPECT_TRUE(t.canLoadHistory());
            EXPECT_FALSE(t.gap());
            v.add(3);
            v.sql("UPDATE events SET pid=2 WHERE ingestion_id>12");
            v.page(t, Mode::increment);
            EXPECT_EQ(t.acknowledged(), 15);
            EXPECT_TRUE(t.entries(arrivals).empty());
            v.add(2);
            v.page(t, Mode::increment);
            EXPECT_EQ(t.joined(3), 12);
            EXPECT_EQ(t.joined(4), 16);
            EXPECT_EQ(t.locate(history, 9), 2u);
            EXPECT_FALSE(t.locate(history, 8));
            auto view = t.visible(v.session, history, 1, 2).wait(v.w);
            auto& positions = std::get<q::EventBatch>(view.result).results;
            EXPECT_EQ(positions[0].ingestion_id, 7);
            EXPECT_EQ(positions[1].ingestion_id, 9);
            v.page(t, Mode::history);
            EXPECT_EQ(t.locate(history, 9), 6u);
            EXPECT_EQ(t.joined(8), 16);
            EXPECT_EQ(identifiers(t.entries(arrivals)), Ids({16, 17}));
        }

        TEST(Viewer, DualRecoveryRetentionAndInvalidation)
        {
            View v(30);
            Tab t(all, 8);
            t.reconnect(v.state);
            v.page(t, Mode::initial);
            v.add(13);
            auto both = [&] {
                v.block(t, Mode::history, history);
                v.block(t, Mode::increment, arrivals);
            };
            both();
            v.session.close();
            EXPECT_THROW(t.wait(v.w), kj::Exception);
            EXPECT_THROW(t.wait(v.w, arrivals), kj::Exception);
            EXPECT_TRUE(t.interrupted(history));
            EXPECT_TRUE(t.interrupted(arrivals));
            EXPECT_EQ(t.remaining(history), 5u);
            EXPECT_EQ(t.remaining(arrivals), 5u);
            EXPECT_EQ(t.committed(history), 8u);
            EXPECT_EQ(t.committed(arrivals), 0u);
            EXPECT_EQ(t.pendingUpper(), 43);
            v.sql("DELETE FROM events WHERE ingestion_id IN (11,12,33,34)");
            v.add(3);
            ASSERT_TRUE(t.reconnect(v.session.connect(v.port)));
            t.start(v.session, Mode::retry_increment);
            v.page(t, Mode::retry_history);
            ASSERT_TRUE(ok(t.wait(v.w, arrivals)));
            EXPECT_EQ(identifiers(t.entries()), Ids({1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 14, 15, 16, 17}));
            EXPECT_EQ(identifiers(t.entries(arrivals)), Ids({31, 32, 33, 35, 36, 37, 38, 39}));
            EXPECT_EQ(t.acknowledged(), 30);
            v.page(t, Mode::increment);
            EXPECT_EQ(t.acknowledged(), 43);
            EXPECT_EQ(t.entries(arrivals).back().ingestion_id, 43);
            v.page(t, Mode::increment);
            EXPECT_EQ(t.acknowledged(), 46);
            v.add(9);
            both();
            t.cancel();
            EXPECT_EQ(t.committed(), 16u);
            EXPECT_EQ(t.acknowledged(), 46);
            EXPECT_TRUE(t.interrupted(history) && t.interrupted(arrivals));
            t.start(v.session, Mode::retry_history, std::make_shared<Handoff>());
            t.start(v.session, Mode::retry_increment, std::make_shared<Handoff>());
            until(v.io, [&] { return t.remaining(history) == 2 && t.remaining(arrivals) == 2; });
            t.replace(all);
            EXPECT_TRUE(t.entries().empty() && t.entries(arrivals).empty());
            EXPECT_FALSE(t.origin());
            v.page(t, Mode::initial);
            v.add(7);
            both();
            t.close();
            until(v.io, [&] { return !v.server.metrics.active; });
            EXPECT_TRUE(ok(v.session.validate(all).wait(v.w)));
        }

        TEST(Viewer, OutOfOrderViewports)
        {
            auto limits = small();
            std::atomic<bool> entered{}, release{};
            limits.progressProbe = [&] {
                if (!entered.exchange(true))
                    while (!release.load())
                        std::this_thread::yield();
            };
            View v(600, limits);
            KJ_DEFER(release = true);
            auto cache = std::make_shared<EventCache>(4096, 2);
            Tab t(all, 5, 0, q::Direction::ascending, cache);
            t.reconnect(v.state);
            Ids many(500);
            std::iota(many.begin(), many.end(), 1);
            auto first = t.lookup(v.session, many).eagerlyEvaluate(nullptr);
            until(v.io, [&] { return entered.load(); });
            auto second = t.lookup(v.session, Ids{500, 501}).wait(v.w);
            ASSERT_TRUE(second.current());
            auto anchor = t.cached(v.state.database_id, 500);
            ASSERT_TRUE(anchor);
            v.page(t, Mode::initial);
            EXPECT_TRUE(second.current());
            release = true;
            auto obsolete = first.wait(v.w);
            EXPECT_FALSE(obsolete.current());
            EXPECT_TRUE(second.current());
            EXPECT_EQ(t.cached(v.state.database_id, 500), anchor);
            EXPECT_TRUE(t.cached(v.state.database_id, 501));
            EXPECT_FALSE(t.cached(v.state.database_id, 1));
            auto next = t.visible(v.session, history, 0, 2);
            v.page(t, Mode::history);
            EXPECT_TRUE(next.wait(v.w).current());
            EXPECT_FALSE(second.current());
            auto stale = t.visible(v.session, history, 2, 2);
            t.replace(all);
            EXPECT_FALSE(stale.wait(v.w).current());
        }

        TEST(Viewer, SharedOwnershipAndRetention)
        {
            View v(20);
            auto db = v.state.database_id;
            auto cache = std::make_shared<EventCache>(4096, 2);
            Tab a(all, 6, 0, q::Direction::ascending, cache), b(all, 6, 0, q::Direction::ascending, cache);
            a.reconnect(v.state);
            b.reconnect(v.state);
            v.page(a, Mode::initial);
            v.page(b, Mode::initial);
            auto read = [&](Tab& t, Ids ids) {
                auto view = t.lookup(v.session, ids).wait(v.w);
                KJ_REQUIRE(view.current());
                return std::get<q::EventBatch>(std::move(view.result));
            };
            auto held = read(a, {1}).results[0].event;
            auto charge = cache->bytes();
            ASSERT_TRUE(held);
            EXPECT_GT(charge, sizeof(*held));
            auto& calls = v.server.metrics.eventCalls;
            ASSERT_EQ(calls, 1u);
            EXPECT_EQ(read(b, {1, 1}).results[1].event, held);
            EXPECT_EQ(calls, 1u);
            v.sql("DELETE FROM events WHERE ingestion_id IN (1,3)");
            auto batch = read(b, {1, 2, 3, 2, 3});
            EXPECT_EQ(batch.results[0].event, held);
            EXPECT_EQ(batch.results[1].event, batch.results[3].event);
            EXPECT_EQ(batch.results[1].event->counter, 2);
            EXPECT_FALSE(batch.results[2].event);
            EXPECT_FALSE(batch.results[4].event);
            EXPECT_EQ(calls, 2u);
            EXPECT_EQ(cache->size(), 2u);
            EXPECT_EQ(std::get<Failure>(v.session.attachment({1, 0, 3}).wait(v.w)).kind, Kind::MISSING);
            read(b, {2});
            read(a, {4});
            EXPECT_FALSE(b.cached(db, 1));
            EXPECT_TRUE(a.cached(db, 2));
            EXPECT_EQ(held->message, "msg");
            EXPECT_FALSE(read(b, {1}).results[0].event);
            EXPECT_FALSE(read(b, {1}).results[0].event);
            EXPECT_EQ(calls, 5u);
            EXPECT_TRUE(b.cached(db, 4));
            auto bytes = std::make_shared<EventCache>(charge, 100);
            Tab tiny(all, 1, 0, q::Direction::ascending, bytes);
            tiny.reconnect(v.state);
            read(tiny, {2});
            read(tiny, {4});
            EXPECT_EQ(bytes->size(), 1u);
            EXPECT_EQ(bytes->bytes(), charge);
            v.sql("UPDATE events SET message=printf('%01000d',5) WHERE ingestion_id=5");
            EXPECT_EQ(read(tiny, {5}).results[0].event->message.size(), 1000u);
            EXPECT_FALSE(tiny.cached(db, 5));
            EXPECT_TRUE(tiny.cached(db, 4));
            EXPECT_EQ(bytes->bytes(), charge);
            auto pending = b.lookup(v.session, Ids{6});
            EXPECT_FALSE(a.reconnect(v.state, true));
            EXPECT_FALSE(b.valid());
            EXPECT_FALSE(pending.wait(v.w).current());
            EXPECT_EQ(cache->size(), 0u);
            EXPECT_FALSE(b.reconnect(v.state));
            EXPECT_TRUE(b.entries().empty());
            EXPECT_EQ(held->counter, 1);
            read(a, {4});
            auto rewind = v.state;
            --rewind.last_ingestion_id;
            EXPECT_FALSE(a.reconnect(rewind));
            EXPECT_FALSE(a.cached(db, 4));
            read(a, {4});
            auto foreign = v.state;
            foreign.database_id = platform::new_uuid();
            EXPECT_FALSE(a.reconnect(foreign));
            EXPECT_EQ(cache->size(), 0u);
        }

        void fillIndex(viewer::ChronologicalIndex& index, int count)
        {
            std::vector<q::EventIndexEntry> entries;
            for (int64_t i = 1; i <= count; ++i)
                entries.push_back({i, {i}});
            index.insert(std::move(entries));
        }

        void settled(ViewportController& controller, View& v)
        {
            while (controller.data().outstanding())
                controller.onChange().wait(v.w);
        }

        TEST(Viewer, IndependentPrefetchAndLocalRendering)
        {
            View v(90);
            Tab tab(all, 10);
            tab.reconnect(v.state);
            viewer::ChronologicalIndex index(v.state.database_id);
            fillIndex(index, 90);
            viewer::ViewportLimits limits;
            limits.screens = 1;
            limits.visibleBatch = 4;
            auto& c = tab.openViewport(limits);
            c.update(v.session, index, 40, 8);
            EXPECT_EQ(c.data().outstanding(), 3u);
            c.changes();
            settled(c, v);
            EXPECT_EQ(c.changes().size(), 8u);
            EXPECT_EQ(c.rpcPositions(), 24u);
            EXPECT_EQ(v.server.metrics.eventCalls, 3u);
            for (int n = 0; n < 50; ++n) {
                for (int i = 40; i < 48; ++i) {
                    auto slot = c.data().lookup(index[i]);
                    ASSERT_TRUE(slot.event);
                    EXPECT_EQ(slot.event->counter, i + 1);
                    EXPECT_EQ(slot.event->attachment.size, 3u);
                }
            }
            c.update(v.session, index, 40, 8);
            EXPECT_EQ(c.data().outstanding(), 0u);
            EXPECT_EQ(c.rpcCalls(), 3u);
            c.update(v.session, index, 41, 8, viewer::Motion::still);
            EXPECT_TRUE(c.data().lookup(index[48]).event);
            settled(c, v);
            EXPECT_EQ(c.rpcPositions(), 25u);
            EXPECT_EQ(v.server.metrics.eventCalls, 4u);
            c.update(v.session, index, 0, 5);
            c.update(v.session, index, 80, 5);
            settled(c, v);
            EXPECT_GT(c.data().stats().cancelled, 0u);
            EXPECT_FALSE(c.data().lookup(index[0]).event);
            EXPECT_EQ(c.data().lookup(index[80]).event->counter, 81);
            c.suspend();
            EXPECT_EQ(c.data().usage().entries, 0u);
            EXPECT_EQ(index.size(), 90u);
        }

        TEST(Viewer, PreviewAcrossTurnsThenImmediateRelease)
        {
            using viewer::Motion;
            View v(1000);
            Tab t(all, 10);
            t.reconnect(v.state);
            viewer::ChronologicalIndex index(v.state.database_id);
            fillIndex(index, 1000);
            auto& c = t.openViewport();
            auto now = Tab::Clock::time_point{};
            for (size_t i = 0; i < 1000; i += 10) {
                c.update(v.session, index, i, 10, Motion::preview, now);
                ASSERT_TRUE(std::holds_alternative<DatabaseState>(v.session.state().wait(v.w)));
                now += 200ms;
                EXPECT_FALSE(c.settle(v.session, index, now));
                EXPECT_FALSE(c.data().settleDue());
                EXPECT_EQ(c.data().lookup(index[i]).key.time.ns, int64_t(i + 1));
                EXPECT_FALSE(c.data().lookup(index[i]).event);
                EXPECT_EQ(c.data().outstanding(), 0u);
                EXPECT_EQ(c.data().demand(), 10u);
            }
            c.retry();
            EXPECT_EQ(v.server.metrics.eventCalls, 0u);
            EXPECT_EQ(v.server.metrics.eventPositions, 0u);
            EXPECT_TRUE(c.settle(v.session, index, now, true));
            settled(c, v);
            EXPECT_EQ(v.server.metrics.eventCalls, 3u);
            EXPECT_EQ(v.server.metrics.eventPositions, 30u);
            EXPECT_EQ(c.data().lookup(index[999]).event->ingestion_id, 1000);
            EXPECT_FALSE(c.settle(v.session, index, now, true));
            c.update(v.session, index, 993, 5, Motion::preview);
            EXPECT_TRUE(c.data().lookup(index[995]).event);
            EXPECT_TRUE(c.settle(v.session, index, now, true));
            settled(c, v);
            EXPECT_EQ(v.server.metrics.eventPositions, 30u);
        }

        TEST(Viewer, RapidMovementAndDatabaseClockAreIndependent)
        {
            using viewer::Motion;
            View v(60);
            Tab t(all, 60);
            t.reconnect(v.state);
            v.page(t, Mode::initial);
            viewer::ChronologicalIndex index(v.state.database_id);
            index.insert(t.entries());
            auto& c = t.openViewport();
            auto now = Tab::Clock::time_point{};
            v.add(1);
            t.notify(v.state, now);
            EXPECT_EQ(t.refreshDue(), now + 500ms);
            for (int i = 0; i < 10; ++i) {
                c.update(v.session, index, 20 + i, 5, Motion::rapid, now + i * 50ms);
                EXPECT_FALSE(c.settle(v.session, index, now + i * 50ms + 49ms));
                v.session.state().wait(v.w);
            }
            EXPECT_EQ(c.data().settleDue(), now + 550ms);
            EXPECT_FALSE(t.refresh(v.session, false, now + 499ms));
            ASSERT_TRUE(t.refresh(v.session, false, now + 500ms));
            ASSERT_TRUE(ok(t.wait(v.w, arrivals)));
            EXPECT_EQ(t.acknowledged(), 61);
            index.insert(t.entries(arrivals));
            c.update(v.session, index, 29, 4, Motion::materialize, now + 540ms);
            EXPECT_EQ(c.data().settleDue(), now + 550ms);
            EXPECT_FALSE(c.settle(v.session, index, now + 549ms));
            EXPECT_EQ(v.server.metrics.eventCalls, 0u);
            EXPECT_EQ(v.server.metrics.eventPositions, 0u);
            ASSERT_TRUE(c.settle(v.session, index, now + 550ms));
            settled(c, v);
            EXPECT_EQ(v.server.metrics.eventPositions, 20u);
            EXPECT_EQ(v.server.metrics.eventCalls, 3u);
            EXPECT_EQ(c.data().lookup(index[29]).event->ingestion_id, 30);
            EXPECT_FALSE(c.data().settleDue());
            EXPECT_FALSE(t.refreshDue());
        }

        TEST(Viewer, PreviewDetachesFromDelayedSharedResponse)
        {
            View v(100);
            auto shared = std::make_shared<EventCache>();
            Tab a(all, 5, 0, q::Direction::ascending, shared), b(all, 5, 0, q::Direction::ascending, shared);
            a.reconnect(v.state);
            b.reconnect(v.state);
            viewer::ChronologicalIndex index(v.state.database_id);
            fillIndex(index, 100);
            viewer::ViewportLimits limits;
            limits.requests = 1;
            auto& ca = a.openViewport(limits);
            limits.screens = 0;
            auto& cb = b.openViewport(limits);
            auto gate = kj::newPromiseAndFulfiller<void>();
            bool pending{};
            v.server.metrics.delayEventReply = [&] {
                pending = true;
                return kj::mv(gate.promise);
            };
            ca.update(v.session, index, 40, 5);
            cb.update(v.session, index, 40, 5);
            until(v.io, [&] { return pending; });
            ASSERT_EQ(v.server.metrics.eventCalls, 1u);
            ca.update(v.session, index, 70, 5, viewer::Motion::preview);
            EXPECT_EQ(ca.data().outstanding(), 0u);
            v.session.state().wait(v.w);
            v.server.metrics.delayEventReply = {};
            gate.fulfiller->fulfill();
            settled(cb, v);
            v.session.state().wait(v.w);
            EXPECT_TRUE(ca.data().previewing());
            EXPECT_FALSE(ca.data().lookup(index[40]).event);
            EXPECT_EQ(cb.data().lookup(index[40]).event->ingestion_id, 41);
            EXPECT_EQ(v.server.metrics.eventCalls, 1u);
            EXPECT_EQ(v.server.metrics.eventPositions, 5u);
            ca.update(v.session, index, 42, 5, viewer::Motion::preview);
            EXPECT_EQ(ca.data().lookup(index[42]).event, cb.data().lookup(index[42]).event);
            EXPECT_FALSE(ca.data().lookup(index[46]).event);
            ca.update(v.session, index, 42, 5, viewer::Motion::jump);
            settled(ca, v);
            EXPECT_EQ(v.server.metrics.eventPositions, 7u);
        }

        TEST(Viewer, PressureRecoveryUsesSharedBody)
        {
            View v(20);
            Tab t(all, 10);
            t.reconnect(v.state);
            viewer::ChronologicalIndex index(v.state.database_id);
            fillIndex(index, 20);
            viewer::ViewportLimits config;
            config.entries = 1;
            config.overflowEntries = 0;
            auto& c = t.openViewport(config);
            c.update(v.session, index, 0, 2);
            settled(c, v);
            ASSERT_EQ(c.data().lookup(index[1]).problem, viewer::Problem::pressure);
            auto body = t.cached(v.state.database_id, 2);
            ASSERT_TRUE(body);
            c.update(v.session, index, 0, 2);
            EXPECT_FALSE(c.data().lookup(index[1]).event);
            c.update(v.session, index, 1, 1);
            EXPECT_EQ(c.data().lookup(index[1]).event, body);
            EXPECT_EQ(c.data().outstanding(), 0u);
            EXPECT_EQ(v.server.metrics.eventCalls, 1u);
            EXPECT_EQ(v.server.metrics.eventPositions, 2u);
        }

        TEST(Viewer, ImmediateActionsAndPreviewLifecycle)
        {
            using viewer::Motion;
            View v(100);
            Tab t(all, 10);
            t.reconnect(v.state);
            viewer::ChronologicalIndex index(v.state.database_id);
            fillIndex(index, 100);
            viewer::ViewportLimits limits;
            limits.screens = 0;
            auto& c = t.openViewport(limits);
            auto now = Tab::Clock::time_point{};
            for (size_t first : {10, 30}) { // Explicit search result and bookmark.
                c.update(v.session, index, 60, 5, Motion::rapid, now);
                c.update(v.session, index, first, 5, Motion::jump, now);
                EXPECT_FALSE(c.data().settleDue());
                EXPECT_EQ(c.data().outstanding(), 1u);
                settled(c, v);
                EXPECT_EQ(c.data().lookup(index[first]).event->ingestion_id, int64_t(first + 1));
            }
            c.update(v.session, index, 31, 5);
            settled(c, v);
            EXPECT_EQ(v.server.metrics.eventPositions, 11u);
            c.update(v.session, index, 60, 5, Motion::rapid, now);
            ASSERT_TRUE(c.settle(v.session, index, now + 1ms, true));
            settled(c, v);
            c.update(v.session, index, 80, 2, Motion::rapid, now);
            c.suspend();
            EXPECT_FALSE(c.settle(v.session, index, now + 1s));
            c.update(v.session, index, 80, 2, Motion::rapid, now);
            EXPECT_TRUE(t.reconnect(v.session.connect(v.port)));
            EXPECT_FALSE(c.settle(v.session, index, now + 1s));
            c.update(v.session, index, 80, 2, Motion::rapid, now);
            t.replace(all);
            t.openViewport().update(v.session, index, 80, 2, Motion::rapid, now);
            EXPECT_FALSE(t.reconnect(v.state, true));
            t.openViewport().update(v.session, index, 80, 2, Motion::rapid, now);
            t.close();
            v.session.state().wait(v.w);
            EXPECT_EQ(v.server.metrics.eventCalls, 4u);
            EXPECT_EQ(v.server.metrics.eventPositions, 16u);
        }

        TEST(Viewer, RapidJumpSendsOnlyFinalVisibleDemand)
        {
            View v(1000);
            Tab t(all, 10);
            t.reconnect(v.state);
            viewer::ChronologicalIndex index(v.state.database_id);
            fillIndex(index, 1000);
            auto& c = t.openViewport();
            for (size_t i = 0; i < 1000; i += 10)
                c.update(v.session, index, i, 10, viewer::Motion::jump);
            EXPECT_EQ(c.rpcCalls(), 0u);
            EXPECT_EQ(c.data().stats().cancelled, 99u);
            settled(c, v);
            EXPECT_EQ(c.rpcCalls(), 1u);
            EXPECT_EQ(c.rpcPositions(), 10u);
            EXPECT_EQ(v.server.metrics.eventCalls, 1u);
            EXPECT_EQ(c.data().lookup(index[999]).event->counter, 1000);
            c.update(v.session, index, 990, 10, viewer::Motion::still);
            settled(c, v);
            EXPECT_EQ(c.rpcPositions(), 30u);
            EXPECT_EQ(v.server.metrics.eventCalls, 3u);
        }

        TEST(Viewer, SharedFlightAndHistoryLifetime)
        {
            View v(20);
            auto shared = std::make_shared<EventCache>(4096, 1);
            Tab a(all, 5, 0, q::Direction::ascending, shared), b(all, 5, 0, q::Direction::ascending, shared);
            a.reconnect(v.state);
            b.reconnect(v.state);
            viewer::ChronologicalIndex index(v.state.database_id);
            fillIndex(index, 20);
            viewer::ViewportLimits limits;
            limits.screens = 0;
            auto& ca = a.openViewport(limits);
            auto& cb = b.openViewport(limits);
            ca.update(v.session, index, 0, 3);
            cb.update(v.session, index, 0, 3);
            EXPECT_EQ(ca.rpcCalls() + cb.rpcCalls(), 0u);
            a.close();
            settled(cb, v);
            EXPECT_EQ(v.server.metrics.eventCalls, 1u);
            auto inspected = cb.data().lookup(index[0]).event;
            ASSERT_TRUE(inspected);
            EXPECT_FALSE(b.cached(v.state.database_id, 1));
            Tab other(all, 5, 0, q::Direction::ascending, shared);
            other.reconnect(v.state);
            auto& peer = other.openViewport(limits);
            peer.update(v.session, index, 0, 3);
            EXPECT_EQ(peer.data().lookup(index[0]).event, inspected);
            EXPECT_EQ(peer.rpcCalls(), 0u);
            v.sql("DELETE FROM events WHERE ingestion_id IN (1,6)");
            peer.update(v.session, index, 5, 1);
            settled(peer, v);
            EXPECT_EQ(peer.data().lookup(index[5]).state, viewer::Readiness::missing);
            peer.update(v.session, index, 5, 1);
            EXPECT_EQ(peer.rpcCalls(), 1u);
            EXPECT_TRUE(b.reconnect(v.session.connect(v.port)));
            cb.update(v.session, index, 0, 1);
            EXPECT_EQ(cb.data().lookup(index[0]).event, inspected);
            cb.update(v.session, index, 8, 2);
            EXPECT_FALSE(other.reconnect(v.state, true));
            EXPECT_FALSE(b.valid());
            EXPECT_EQ(cb.data().outstanding(), 0u);
            EXPECT_FALSE(cb.data().lookup(index[0]).event);
            EXPECT_EQ(shared->size(), 0u);
            EXPECT_FALSE(b.reconnect(v.state));
            auto& restored = b.openViewport(limits);
            restored.update(v.session, index, 0, 1);
            settled(restored, v);
            EXPECT_EQ(restored.data().lookup(index[0]).state, viewer::Readiness::missing);
            EXPECT_EQ(inspected->ingestion_id, 1);
            restored.update(v.session, index, 7, 1);
            EXPECT_FALSE(b.reconnect({{7, 8}, 1}));
            EXPECT_EQ(shared->size(), 0u);
        }

        TEST(Viewer, ControllerSplitAndDisconnect)
        {
            auto smallLimits = small();
            smallLimits.native.max_event_ids = 2;
            smallLimits.native.max_event_bytes = sizeof(q::RetrievedEvent) + 20;
            smallLimits.event_bytes = 512;
            smallLimits.single_bytes = 4096;
            View v(10, smallLimits);
            v.sql("UPDATE events SET message=printf('%06000d',1) WHERE ingestion_id=4");
            Tab t(all, 5);
            t.reconnect(v.state);
            viewer::ChronologicalIndex index(v.state.database_id);
            fillIndex(index, 10);
            viewer::ViewportLimits limits;
            limits.screens = 0;
            limits.requests = 1;
            auto& c = t.openViewport(limits);
            c.update(v.session, index, 0, 4);
            settled(c, v);
            EXPECT_EQ(v.server.metrics.eventCalls, 7u);
            EXPECT_EQ(c.data().lookup(index[3]).problem, viewer::Problem::oversized);
            for (int i = 0; i < 3; ++i)
                EXPECT_EQ(c.data().lookup(index[i]).event->ingestion_id, i + 1);
            c.update(v.session, index, 0, 4);
            EXPECT_EQ(c.rpcCalls(), 7u);
            c.update(v.session, index, 5, 2);
            v.session.close();
            settled(c, v);
            EXPECT_EQ(c.data().lookup(index[5]).problem, viewer::Problem::disconnected);
            EXPECT_TRUE(t.reconnect(v.session.connect(v.port)));
            c.update(v.session, index, 5, 2);
            c.retry();
            settled(c, v);
            EXPECT_EQ(c.data().lookup(index[6]).event->ingestion_id, 7);
            c.update(v.session, index, 8, 2);
            t.replace(all);
            EXPECT_FALSE(t.cached(v.state.database_id, 9));
        }

        TEST(Viewer, SplitOnlySizeFailures)
        {
            auto limits = small();
            limits.native.max_event_ids = 3;
            limits.native.max_event_bytes = sizeof(q::RetrievedEvent) + 20;
            limits.event_bytes = 512;
            limits.single_bytes = 4096;
            {
                View v(10, limits);
                Tab t(all, 5);
                t.reconnect(v.state);
                auto& calls = v.server.metrics.eventCalls;
                auto merged = t.lookup(v.session, Ids{4, 3, 2, 3, 1}).wait(v.w);
                auto& entries = std::get<q::EventBatch>(merged.result).results;
                ASSERT_EQ(entries.size(), 5u);
                EXPECT_EQ(calls, 7u); // count refusal, two aggregate refusals, four unique bodies
                EXPECT_EQ(entries[0].event->counter, 4);
                EXPECT_EQ(entries[1].event, entries[3].event);
                EXPECT_EQ(entries[2].event->counter, 2);
                EXPECT_EQ(entries[4].event->counter, 1);
                v.sql("UPDATE events SET message=printf('%06000d',1) WHERE ingestion_id=5");
                auto big = t.lookup(v.session, Ids{5}).wait(v.w);
                EXPECT_TRUE(limited(big.result));
                EXPECT_EQ(calls, 8u);
            }
            limits.total_ordinary = 1;
            View busy(10, limits);
            Tab blocked(all, 3);
            blocked.reconnect(busy.state);
            auto addr = busy.io.provider->getNetwork().parseAddress("127.0.0.1", busy.port).wait(busy.w);
            auto stream = addr->connect().wait(busy.w);
            capnp::TwoPartyClient transport(*stream);
            auto reader = transport.bootstrap().castAs<wire::LogReader>();
            auto req = reader.getEventsRequest();
            req.initIds(1).set(0, 1);
            auto held = req.send().wait(busy.w);
            ASSERT_TRUE(held.getResult().isEvents());
            auto failure = blocked.lookup(busy.session, Ids{2, 3}).wait(busy.w);
            EXPECT_TRUE(limited(failure.result));
            EXPECT_EQ(busy.server.metrics.eventCalls, 2u);
            viewer::ChronologicalIndex index(busy.state.database_id);
            fillIndex(index, 10);
            viewer::ViewportLimits config;
            config.screens = 0;
            auto& c = blocked.openViewport(config);
            c.update(busy.session, index, 1, 2);
            settled(c, busy);
            EXPECT_EQ(c.data().lookup(index[1]).problem, viewer::Problem::admission);
            EXPECT_EQ(c.rpcCalls(), 1u);
            EXPECT_EQ(busy.server.metrics.eventCalls, 3u);
        }

        TEST(Publication, CoalescedWakeAndRearm)
        {
            View v(4);
            Ids fast, slow;
            auto gate = kj::newPromiseAndFulfiller<void>();
            auto delayed = v.session.observe([&](DatabaseState s) -> kj::Promise<void> {
                slow.push_back(s.last_ingestion_id);
                if (slow.size() == 1)
                    return kj::mv(gate.promise);
                return kj::READY_NOW;
            });
            auto sub = v.session.observe([&](DatabaseState s) -> kj::Promise<void> {
                fast.push_back(s.last_ingestion_id);
                return kj::READY_NOW;
            });
            until(v.io, [&] { return !fast.empty() && !slow.empty(); });
            EXPECT_EQ(fast, Ids{4});
            EXPECT_EQ(v.server.metrics.commitWakes, 0u);
            // Block the KJ owner while the writer commits repeatedly.
            std::jthread writer([&] {
                for (int i = 0; i < 20; ++i)
                    v.add(1);
            });
            writer.join();
            EXPECT_EQ(v.server.metrics.commitWakes, 0u);
            EXPECT_EQ(v.pub.snapshot().last_ingestion_id, 24);
            v.server.metrics.beforeRearm = [&] {
                if (v.server.metrics.commitWakes == 1) {
                    std::jthread race([&] { v.add(1); });
                    race.join();
                }
            };
            until(v.io, [&] { return fast.back() == 25; });
            EXPECT_EQ(v.server.metrics.commitWakes, 2u);
            EXPECT_EQ(slow, Ids{4});
            gate.fulfiller->fulfill();
            until(v.io, [&] { return slow.size() == 2; });
            EXPECT_EQ(slow.back(), 25);
            auto next = v.server.changed();
            std::latch armed(1);
            std::jthread wake([&] {
                armed.wait();
                v.add(1);
            });
            auto signal = kj::evalLater([&] { armed.count_down(); }).eagerlyEvaluate(nullptr);
            next.wait(v.w);
            wake.join();
            EXPECT_EQ(v.server.current(), v.state);
            EXPECT_EQ(v.server.metrics.commitWakes, 3u);
            v.pub.publish(v.state);
            EXPECT_TRUE(ok(v.session.validate(all).wait(v.w)));
            EXPECT_EQ(v.server.metrics.commitWakes, 3u);
            v.add(1);
            v.server.shutdown();
            idle(v.server);
        }

        TEST(Publication, WriterGenerationAndServiceStop)
        {
            Files db;
            auto state = db.seed(7);
            auto io = kj::setupAsyncIo();
            Session client(io);
            struct Ports {
                std::mutex mutex;
                std::condition_variable changed;
                std::vector<unsigned> ports;
                unsigned wait(size_t index)
                {
                    std::unique_lock lock(mutex);
                    KJ_REQUIRE(changed.wait_for(lock, 10s, [&] { return ports.size() > index; }));
                    return ports[index];
                }
            } ports;
            daemon::Destination destination{
                &ports, [](void* p, daemon::Level, const char* text) noexcept {
                    unsigned port{};
                    if (std::sscanf(text, "experimental query RPC listening on 127.0.0.1:%u", &port) == 1) {
                        auto& out = *static_cast<Ports*>(p);
                        std::lock_guard lock(out.mutex);
                        out.ports.push_back(port);
                        out.changed.notify_one();
                    }
                    return true;
                }};
            {
                daemon::QueryService service(db.dir, destination);
                service.online(state);
                EXPECT_EQ(client.connect(ports.wait(0)), state);
                auto sub = client.observe([](DatabaseState) -> kj::Promise<void> { return kj::READY_NOW; });
                EXPECT_TRUE(ok(client.validate(all).wait(io.waitScope)));
                service.online(state);
                sub.wait(io.waitScope);
                EXPECT_EQ(client.connect(ports.wait(1)), state);
                service.offline();
                service.online(state);
                EXPECT_EQ(client.connect(ports.wait(2)), state);
            }
            EXPECT_THROW(client.state().wait(io.waitScope), kj::Exception);
            daemon::QueryService offline(db.dir, destination);
        }
    } // namespace
} // namespace logweaver::impl::rpc
