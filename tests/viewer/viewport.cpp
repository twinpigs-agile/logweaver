// File: tests/viewer/viewport.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/viewer/viewport.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <set>

namespace logweaver::impl::viewer {
    namespace {
        using Ids = std::vector<Id>;
        using Results = std::vector<query::EventResult>;
        constexpr Uuid db{1, 2};

        Body event(Id id, size_t bytes = 0, int64_t time = 0)
        {
            auto body = std::make_shared<query::RetrievedEvent>();
            body->ingestion_id = id;
            body->time.ns = time ? time : id * 10;
            body->message.resize(bytes, 'a');
            return body;
        }

        void deliver(ViewportCache& cache, const Fetch& job, size_t bytes = 0)
        {
            Results results;
            for (auto id : job.ids)
                results.push_back({id, event(id, bytes)});
            cache.complete(job.ticket, results);
        }

        Ids drain(ViewportCache& cache)
        {
            Ids ids;
            while (auto job = cache.next()) {
                ids.insert(ids.end(), job->ids.begin(), job->ids.end());
                deliver(cache, *job);
            }
            return ids;
        }

        struct ViewportTest : testing::Test {
            ChronologicalIndex index{db};
            ViewportLimits limits;
            ViewportTest()
            {
                std::vector<EventIndexEntry> entries;
                for (Id i = 1; i <= 1000; ++i)
                    entries.push_back({i, {i * 10}});
                index.insert(std::move(entries));
                limits.screens = 0;
            }
        };

        TEST_F(ViewportTest, EmptyLimitsAndPartialReadiness)
        {
            ViewportCache cache(limits);
            ChronologicalIndex empty(db);
            cache.update(empty, 0, 0);
            EXPECT_FALSE(cache.next());
            EXPECT_THROW(cache.update(index, SIZE_MAX, 1), std::out_of_range);
            EXPECT_THROW(cache.update(index, 1, SIZE_MAX), std::out_of_range);
            cache.update(index, 498, 4, Motion::still, [](auto key) {
                return key.ingestion_id == 500 ? event(500) : Body{};
            });
            EXPECT_EQ(cache.changes().size(), 4u);
            EXPECT_EQ(cache.lookup(index[498]).state, Readiness::unrequested);
            EXPECT_EQ(cache.lookup(index[499]).event->ingestion_id, 500);
            auto job = cache.next().value();
            EXPECT_EQ(job.ids, Ids({499, 501, 502}));
            EXPECT_EQ(cache.lookup(index[500]).state, Readiness::loading);
            EXPECT_EQ(cache.changes().size(), 3u);
            cache.complete(job.ticket, Results{{499, event(499)}, {501, {}}, {502, event(502)}});
            EXPECT_EQ(cache.changes().size(), 3u);
            for (int i = 0; i < 100; ++i) {
                EXPECT_EQ(cache.lookup(index[500]).state, Readiness::missing);
                EXPECT_EQ(cache.lookup(index[501]).event->ingestion_id, 502);
            }
            EXPECT_TRUE(cache.changes().empty());
            cache.update(index, 498, 4);
            EXPECT_FALSE(cache.next());
            EXPECT_EQ(cache.stats().issued, 1u);
            cache.update(index, 1000, 0);
            EXPECT_EQ(cache.usage().entries, 0u);
            limits.positions = 0;
            EXPECT_THROW(ViewportCache{limits}, std::invalid_argument);
        }

        TEST_F(ViewportTest, MovementAndIdle)
        {
            ViewportCache cache(limits);
            for (auto [first, expected] : std::vector<std::pair<size_t, size_t>>{
                     {15, 20}, {16, 1}, {26, 10}, {46, 20}, {800, 20}, {799, 1}, {15, 0}}) {
                cache.update(index, first, 20);
                EXPECT_EQ(drain(cache).size(), expected);
                for (size_t i = first; i < first + 20; ++i)
                    EXPECT_EQ(cache.lookup(index[i]).event->ingestion_id, Id(i + 1));
            }
            EXPECT_EQ(cache.stats().positions, 72u);
            EXPECT_EQ(cache.outstanding(), 0u);
            EXPECT_FALSE(cache.next());
        }

        TEST_F(ViewportTest, DirectionReversalAndBalance)
        {
            limits.screens = 2;
            limits.directional = true;
            ViewportCache cache(limits);
            cache.update(index, 30, 2);
            auto visible = cache.next().value();
            EXPECT_EQ(visible.ids, Ids({31, 32}));
            auto near = cache.next().value();
            EXPECT_EQ(near.priority, Priority::adjacent);
            EXPECT_EQ(near.ids, Ids({30, 33, 29, 34}));
            EXPECT_FALSE(cache.next());
            deliver(cache, near);
            auto far = cache.next().value();
            EXPECT_EQ(far.priority, Priority::speculative);
            EXPECT_EQ(far.ids, Ids({28, 35, 27, 36}));
            cache.update(index, 100, 2);
            EXPECT_FALSE(cache.pending(visible.ticket));
            EXPECT_FALSE(cache.pending(far.ticket));
            EXPECT_EQ(drain(cache), Ids({101, 102, 103, 100, 104, 99, 105, 106, 107, 108}));
            cache.update(index, 60, 2);
            EXPECT_EQ(drain(cache), Ids({61, 62, 60, 63, 59, 64, 58, 57, 56, 55}));
            cache.update(index, 60, 2, Motion::still);
            EXPECT_EQ(drain(cache), Ids({65, 66}));
            deliver(cache, visible);
            deliver(cache, far);
            EXPECT_EQ(cache.stats().obsolete, 2u);
            EXPECT_FALSE(cache.lookup(index[30]).event);
            EXPECT_EQ(cache.lookup(index[60]).event->ingestion_id, 61);
        }

        TEST_F(ViewportTest, ReuseOverlapAndPreemptSpeculation)
        {
            limits.requests = 2;
            limits.positions = 6;
            limits.prefetchBatch = 1;
            limits.screens = 2;
            ViewportCache cache(limits);
            cache.update(index, 20, 3);
            auto a = cache.next().value(), b = cache.next().value();
            EXPECT_EQ(cache.requested(), 4u);
            EXPECT_FALSE(cache.next());
            cache.update(index, 22, 3);
            EXPECT_TRUE(cache.pending(a.ticket));
            EXPECT_FALSE(cache.pending(b.ticket));
            auto c = cache.next().value();
            EXPECT_EQ(c.ids, Ids({24, 25}));
            deliver(cache, c);
            EXPECT_EQ(cache.lookup(index[22]).state, Readiness::loading);
            deliver(cache, a);
            EXPECT_EQ(cache.lookup(index[22]).event->ingestion_id, 23);
            for (size_t i = 1; i < 950; i += 7) {
                cache.update(index, i, 4);
                while (cache.next()) {}
                EXPECT_LE(cache.outstanding(), 2u);
                EXPECT_LE(cache.requested(), 6u);
                EXPECT_LE(cache.demand(), 20u);
            }
            auto pos = cache.first();
            cache.suspend();
            EXPECT_EQ(cache.first(), pos);
            EXPECT_EQ(cache.outstanding(), 0u);
            EXPECT_EQ(cache.usage().entries, 0u);
            EXPECT_TRUE(cache.paused());
            EXPECT_FALSE(cache.next());
            EXPECT_EQ(index.size(), 1000u);
        }

        TEST_F(ViewportTest, LogicalDistanceAndIndependentInspection)
        {
            limits.entries = 5;
            limits.screens = 2;
            ViewportCache cache(limits);
            cache.update(index, 498, 1);
            EXPECT_EQ(drain(cache).size(), 5u);
            auto saved = cache.lookup(index[496]).event;
            cache.update(index, 500, 1, Motion::still);
            EXPECT_EQ(drain(cache), Ids({502, 503}));
            EXPECT_EQ(cache.usage().entries, 5u);
            EXPECT_FALSE(cache.lookup(index[496]).event);
            EXPECT_EQ(saved->ingestion_id, 497);
            for (size_t i = 498; i <= 502; ++i)
                EXPECT_TRUE(cache.lookup(index[i]).event);
            cache.update(index, 498, 1, Motion::still);
            EXPECT_EQ(drain(cache), Ids({498, 497}));
            EXPECT_FALSE(cache.lookup(index[502]).event);
            EXPECT_EQ(cache.stats().displayed, 1u);
        }

        TEST(ViewportPressure, DefaultWindowShrinksToLastSixteen)
        {
            ChronologicalIndex index(db);
            std::vector<EventIndexEntry> entries;
            for (Id i = 1; i <= 100; ++i)
                entries.push_back({i, {i * 10}});
            index.insert(std::move(entries));
            ViewportCache cache;
            cache.update(index, 0, 100);
            constexpr size_t large = 384 * 1024;
            while (auto job = cache.next()) {
                ASSERT_LT(cache.stats().issued, 20u);
                deliver(cache, *job, large);
            }
            EXPECT_EQ(cache.usage().entries, 42u);
            EXPECT_EQ(cache.usage().overflowEntries, 42u);
            for (size_t i = 0; i < 100; ++i)
                EXPECT_EQ(cache.lookup(index[i]).problem, i < 84 ? Problem::none : Problem::pressure);
            for (int i = 0; i < 10; ++i) {
                cache.update(index, 0, 100);
                ASSERT_FALSE(cache.next());
            }

            cache.update(index, 84, 16);
            EXPECT_EQ(cache.usage().entries, 42u);
            EXPECT_EQ(cache.usage().overflowEntries, 0u);
            auto recovered = cache.next();
            ASSERT_TRUE(recovered);
            ASSERT_EQ(recovered->priority, Priority::visible);
            ASSERT_EQ(recovered->ids.size(), 16u);
            deliver(cache, *recovered, large);
            for (size_t row = 84; row < 100; ++row) {
                auto cell = cache.lookup(index[row]);
                ASSERT_TRUE(cell.event);
                EXPECT_EQ(cell.event->ingestion_id, Id(row + 1));
            }
            EXPECT_LE(cache.usage().bytes, 16u * 1024 * 1024);
            EXPECT_LE(cache.usage().overflowBytes, 16u * 1024 * 1024);
            EXPECT_FALSE(cache.next());
        }

        TEST_F(ViewportTest, AffordableVisiblePrefixAndStableLargeRefusal)
        {
            limits.bytes = bodyBytes(*event(1, 50));
            limits.overflowEntries = 0;
            ViewportCache cache(limits);
            cache.update(index, 0, 4);
            cache.complete(cache.next()->ticket, Results{{1, event(1, 50)}, {2, event(2, 50)},
                                                         {3, event(3, 50)}, {4, event(4, 100)}});
            cache.update(index, 1, 3);
            auto only = cache.next().value();
            EXPECT_EQ(only.ids, Ids({2}));
            cache.update(index, 1, 3);
            EXPECT_FALSE(cache.next());
            deliver(cache, only, 50);
            cache.update(index, 2, 2, Motion::preview);
            EXPECT_FALSE(cache.next());
            cache.update(index, 2, 2, Motion::still);
            EXPECT_EQ(drain(cache), Ids({3}));
            for (int i = 0; i < 10; ++i) {
                cache.update(index, 3, 1);
                EXPECT_EQ(cache.lookup(index[3]).problem, Problem::pressure);
                EXPECT_FALSE(cache.next());
            }
        }

        TEST_F(ViewportTest, SizeMissingAndServiceFailuresRemainClosed)
        {
            limits.visibleBatch = 1;
            ViewportCache cache(limits);
            cache.update(index, 10, 6);
            deliver(cache, cache.next().value());
            cache.complete(cache.next()->ticket, Results{{12, {}}});
            for (auto p : {Problem::size, Problem::database, Problem::admission, Problem::disconnected})
                cache.fail(cache.next()->ticket, p);
            cache.update(index, 11, 5, Motion::preview);
            cache.update(index, 11, 5, Motion::still);
            EXPECT_FALSE(cache.next());
            EXPECT_EQ(cache.lookup(index[11]).state, Readiness::missing);
            EXPECT_EQ(cache.lookup(index[12]).problem, Problem::oversized);
            EXPECT_EQ(cache.lookup(index[13]).problem, Problem::database);
            EXPECT_EQ(cache.lookup(index[14]).problem, Problem::admission);
            EXPECT_EQ(cache.lookup(index[15]).problem, Problem::disconnected);
        }

        TEST_F(ViewportTest, PreviewAcrossPivotAndDelayedCompletion)
        {
            ViewportCache cache;
            cache.update(index, 490, 10);
            auto visible = cache.next().value();
            auto spec = cache.next().value();
            cache.update(index, 498, 5, Motion::preview);
            EXPECT_TRUE(cache.previewing());
            EXPECT_EQ(cache.demand(), 5u);
            EXPECT_EQ(cache.outstanding(), 0u);
            deliver(cache, spec);
            deliver(cache, visible);
            cache.retry();
            EXPECT_FALSE(cache.next());
            EXPECT_EQ(cache.stats().obsolete, 2u);
            auto body = event(500); // A genuine, empty message.
            cache.update(index, 498, 6, Motion::preview,
                         [&](auto key) { return key.ingestion_id == 500 ? body : Body{}; });
            EXPECT_EQ(cache.lookup(index[499]).event, body);
            EXPECT_TRUE(body->message.empty());
            auto placeholder = cache.lookup(index[500]);
            EXPECT_EQ(placeholder.key.time.ns, 5010);
            EXPECT_EQ(placeholder.state, Readiness::unrequested);
            EXPECT_FALSE(placeholder.event);
            EXPECT_FALSE(cache.next());
            cache.update(index, 499, 1, Motion::preview);
            EXPECT_EQ(cache.lookup(index[499]).event, body);
            EXPECT_FALSE(cache.next());
            cache.update(index, 498, 4, Motion::still);
            auto final = cache.next().value();
            EXPECT_EQ(final.ids, Ids({499, 501, 502}));
            EXPECT_EQ(final.priority, Priority::visible);
            deliver(cache, final);
            EXPECT_EQ(cache.next().value().priority, Priority::adjacent);
        }

        TEST_F(ViewportTest, RapidDeadlineAndMaterialization)
        {
            using namespace std::chrono_literals;
            using Clock = ViewportCache::Clock;
            auto start = Clock::time_point{};
            ViewportCache cache;
            cache.update(index, 498, 6, Motion::rapid, {}, start);
            EXPECT_EQ(cache.settleDue(), start + 100ms);
            cache.update(index, 499, 5, Motion::rapid, {}, start + 60ms);
            EXPECT_EQ(cache.settleDue(), start + 160ms);
            auto anchor = index.capture(499, 4);
            index.insert({{1001, {-5}}, {1002, {5001}}});
            auto row = index.resolve(anchor)->row;
            cache.update(index, row, 4, Motion::materialize, {}, start + 150ms);
            EXPECT_EQ(row, 500u);
            EXPECT_EQ(cache.first(), row);
            EXPECT_EQ(cache.settleDue(), start + 160ms);
            EXPECT_FALSE(cache.canSettle(index, start + 159ms));
            EXPECT_TRUE(cache.canSettle(index, start + 160ms));
            EXPECT_TRUE(cache.canSettle(index, start + 161ms));
            EXPECT_FALSE(cache.next());
            cache.update(index, row, 4, Motion::preview, {}, start + 161ms);
            EXPECT_FALSE(cache.settleDue());
            EXPECT_FALSE(cache.canSettle(index, start + 1h));
            EXPECT_TRUE(cache.canSettle(index, start + 1h, true));
            cache.update(index, row, 4, Motion::still);
            auto job = cache.next().value();
            EXPECT_EQ(job.ids, Ids({500, 1002, 501, 502}));
            EXPECT_FALSE(cache.settleDue());
            EXPECT_FALSE(cache.canSettle(index, start + 1h, true));
        }

        TEST_F(ViewportTest, EmptyResetSuspendAndCustomDelay)
        {
            using namespace std::chrono_literals;
            auto now = ViewportCache::Clock::time_point{};
            limits.settleDelay = 33ms;
            ViewportCache cache(limits);
            ChronologicalIndex empty(db);
            cache.update(empty, 0, 0, Motion::preview);
            EXPECT_FALSE(cache.next());
            cache.update(index, 4, 0, Motion::rapid, {}, now);
            EXPECT_EQ(cache.settleDue(), now + 33ms);
            EXPECT_FALSE(cache.next());
            cache.suspend();
            EXPECT_FALSE(cache.settleDue());
            cache.update(index, 8, 2, Motion::materialize);
            EXPECT_FALSE(cache.next());
            cache.update(index, 30, 2, Motion::rapid, {}, now);
            index.clear();
            EXPECT_FALSE(cache.canSettle(index, now + 40ms));
            cache.reset();
            EXPECT_FALSE(cache.previewing());
            EXPECT_FALSE(cache.settleDue());
            limits.settleDelay = -1ms;
            EXPECT_THROW(ViewportCache{limits}, std::invalid_argument);
        }

        TEST_F(ViewportTest, BoundedOverflowAndNoRefetch)
        {
            limits.bytes = bodyBytes(*event(1, 10));
            limits.overflowEntries = 1;
            limits.overflowBytes = bodyBytes(*event(1, 100));
            ViewportCache cache(limits);
            cache.update(index, 0, 4);
            auto job = cache.next().value();
            cache.complete(job.ticket, Results{{1, event(1, 50)}, {2, event(2, 10)},
                                               {3, event(3, 50)}, {4, event(4, 500)}});
            EXPECT_EQ(cache.usage().bytes, limits.bytes);
            EXPECT_EQ(cache.usage().overflowEntries, 1u);
            EXPECT_LE(cache.usage().overflowBytes, limits.overflowBytes);
            EXPECT_TRUE(cache.lookup(index[0]).event);
            EXPECT_TRUE(cache.lookup(index[1]).event);
            for (size_t row : {2, 3})
                EXPECT_EQ(cache.lookup(index[row]).problem, Problem::pressure);
            cache.update(index, 0, 4);
            EXPECT_FALSE(cache.next());
            cache.update(index, 8, 1);
            EXPECT_EQ(cache.usage().overflowBytes, 0u);
            deliver(cache, cache.next().value(), 500);
            EXPECT_FALSE(cache.next());
            EXPECT_EQ(cache.lookup(index[8]).problem, Problem::pressure);
        }

        TEST_F(ViewportTest, PriorityUnderBytePressure)
        {
            limits.screens = 2;
            limits.bytes = 3 * bodyBytes(*event(1));
            ViewportCache cache(limits);
            cache.update(index, 20, 1);
            auto visible = cache.next().value();
            drain(cache);
            deliver(cache, visible);
            for (size_t row = 18; row <= 22; ++row)
                EXPECT_EQ(bool(cache.lookup(index[row]).event), row >= 19 && row <= 21);
            EXPECT_EQ(cache.usage().entries, 3u);
            EXPECT_FALSE(cache.next());
        }

        TEST_F(ViewportTest, AnchorAndBackfill)
        {
            ViewportCache cache(limits);
            cache.update(index, 498, 5);
            drain(cache);
            auto anchor = index.capture(500, -2);
            auto pinned = cache.lookup(anchor.key).event;
            index.insert({{1001, {-10}}, {1002, {5}}, {1003, {9000}}});
            auto row = index.resolve(anchor)->row;
            EXPECT_EQ(row, 502u);
            cache.update(index, row - 2, 5);
            EXPECT_FALSE(cache.next());
            index.insert({{1004, {5005}}, {1005, {5015}}});
            row = index.resolve(anchor)->row;
            cache.update(index, row - 2, 5);
            auto job = cache.next().value();
            EXPECT_EQ(job.ids, Ids({1004, 1005}));
            cache.complete(job.ticket, Results{{1004, event(1004, 0, 5005)}, {1005, event(1005, 0, 5015)}});
            EXPECT_EQ(cache.lookup(anchor.key).event, pinned);
            index.erase_one(anchor.key);
            cache.update(index, index.resolve(anchor)->row - 2, 5);
            EXPECT_FALSE(cache.lookup(anchor.key).event);
            EXPECT_FALSE(cache.next());
            index.reset(db);
            index.insert({anchor.key});
            cache.update(index, 0, 1);
            auto again = cache.next().value();
            EXPECT_EQ(again.ids, Ids({501}));
        }

        TEST_F(ViewportTest, BoundedSubdivisionAndFailures)
        {
            ViewportCache cache(limits);
            cache.update(index, 0, 7);
            for (int i = 0; i < 13; ++i) {
                auto job = cache.next().value();
                cache.fail(job.ticket, Problem::size);
            }
            EXPECT_FALSE(cache.next());
            for (size_t row = 0; row < 7; ++row)
                EXPECT_EQ(cache.lookup(index[row]).problem, Problem::oversized);
            for (auto p : {Problem::admission, Problem::database, Problem::cancelled, Problem::disconnected}) {
                cache.retry();
                auto job = cache.next().value();
                EXPECT_EQ(job.ids.size(), 7u);
                cache.fail(job.ticket, p);
                cache.update(index, 0, 7);
                EXPECT_FALSE(cache.next());
                EXPECT_EQ(cache.lookup(index[0]).problem, p);
            }
            cache.retry();
            cache.complete(cache.next()->ticket, Results{{2, event(2)}});
            EXPECT_EQ(cache.lookup(index[0]).problem, Problem::invalid);
            limits.responseBytes = bodyBytes(*event(1));
            ViewportCache small(limits);
            small.update(index, 0, 2);
            deliver(small, small.next().value());
            EXPECT_FALSE(small.lookup(index[0]).event);
            EXPECT_EQ(drain(small), Ids({1, 2}));
        }
    } // namespace
} // namespace logweaver::impl::viewer
