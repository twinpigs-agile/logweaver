// File: tests/rpc/navigation.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "support.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <iomanip>
#include <iostream>

using namespace logweaver::impl;
using namespace logweaver::impl::rpc;

namespace {
    using Clock = viewer::ViewportCache::Clock;
    using viewer::Motion;
    enum Policy { visible, symmetric, directional, preview };
    enum Path { one, ten, page, newer, older, reversal, jumps, drag, burst, tail };

    struct Trace {
        Path path;
        size_t rows;
        int interval;
        int delay;
    };

    constexpr Trace traces[] = {
        {one, 50, 100, 20}, {ten, 100, 33, 20}, {page, 200, 100, 50},
        {newer, 100, 16, 0}, {newer, 100, 16, 20}, {newer, 100, 16, 50},
        {newer, 100, 16, 100}, {older, 100, 33, 100}, {reversal, 100, 33, 50},
        {jumps, 50, 50, 50}, {drag, 100, 33, 100}, {burst, 200, 16, 50}, {tail, 50, 50, 20}
    };

    struct Fixture {
        Files db;
        DatabaseState state = db.seed(20000, true);
        kj::AsyncIoContext io = kj::setupAsyncIo();
        kj::Timer& timer = io.provider->getTimer();
        Publisher pub{state};
        Server server{io, db.file, pub};
        Session session{io};
        Fixture()
        {
            KJ_REQUIRE(session.connect(server.start()) == state);
        }
    };

    double milliseconds(Clock::time_point from)
    {
        return std::chrono::duration<double, std::milli>(Clock::now() - from).count();
    }

    size_t position(Trace trace, size_t step)
    {
        switch (trace.path) {
        case one: return 5000 + step;
        case ten: return 5000 + 10 * step;
        case page: return 5000 + trace.rows * step;
        case newer: return 5000 + 40 * step;
        case older: return 5000 - 40 * step;
        case reversal: return step == 6 ? 4850 : 5000 + 40 * step;
        case jumps: return 2000 + (step * 3001) % 15000;
        case drag: return 1200 + step * 900;
        case burst: return 2000 + step * 180;
        case tail: return 10000 + 10 * step - trace.rows;
        }
        throw std::logic_error("Unknown trace");
    }

    void run(Fixture& f, Trace trace, Policy policy, int trial)
    {
        auto& metrics = f.server.metrics;
        metrics.delayEventReply = {};
        if (trace.delay)
            metrics.delayEventReply = [&f, ms = trace.delay] {
                return f.timer.afterDelay(ms * kj::MILLISECONDS);
            };
        const auto calls = metrics.eventCalls;
        const auto ids = metrics.eventPositions;
        viewer::ChronologicalIndex index(f.state.database_id);
        std::vector<q::EventIndexEntry> entries;
        for (int64_t i = 1; i <= (trace.path == tail ? 10000 : 20000); ++i)
            entries.push_back({i, {i}});
        index.insert(std::move(entries));

        Tab tab(all, 100);
        tab.reconnect(f.state);
        viewer::ViewportLimits limits;
        limits.screens = policy == visible ? 0 : 2;
        limits.directional = policy == directional;
        auto& c = tab.openViewport(limits);
        const auto& data = c.data();
        auto& w = f.io.waitScope;
        size_t peak{}, positions{}, hits{}, first{};
        auto sample = [&] {
            peak = std::max(peak, data.outstanding());
            positions = std::max(positions, data.requested());
        };
        const bool lazy = policy == preview && trace.path != tail;
        // Absolute deadlines. The loop services any outstanding RPCs between
        // consecutive movements. Never drain demand inside the gesture.
        auto origin = f.timer.now();
        Clock::time_point last;
        for (size_t step = 0; step <= 6; ++step) {
            int offset = int(step) * trace.interval;
            if (trace.path == drag && step >= 3)
                offset += 180;
            f.timer.atTime(origin + offset * kj::MILLISECONDS).wait(w);
            if (trace.path == tail && step) {
                entries.clear();
                for (int64_t i = int64_t(index.size()) + 1; i <= 10000 + int64_t(step) * 10; ++i)
                    entries.push_back({i, {i}});
                index.insert(entries);
            }
            first = position(trace, step);
            last = Clock::now();
            auto motion = !lazy ? Motion::infer : trace.path == drag ? Motion::preview : Motion::rapid;
            c.update(f.session, index, first, trace.rows, motion, last);
            for (size_t i = first; i < first + trace.rows; ++i)
                hits += bool(data.lookup(index[i]).event);
            sample();
        }

        std::vector<q::EventIndexEntry> remaining;
        for (size_t i = first; i < first + trace.rows; ++i)
            if (!data.lookup(index[i]).event)
                remaining.push_back(index[i]);
        const auto missing = remaining.size();
        double earliest = missing ? -1 : 0, full = earliest, retrieval = earliest;
        auto activation = last;
        if (lazy) {
            KJ_REQUIRE(metrics.eventCalls == calls && metrics.eventPositions == ids);
            if (auto due = data.settleDue()) {
                while (Clock::now() < *due) {
                    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(*due - Clock::now()).count();
                    if (ns > 0)
                        f.timer.afterDelay(ns * kj::NANOSECONDS).wait(w);
                }
            }
            activation = Clock::now();
            KJ_REQUIRE(c.settle(f.session, index, activation, trace.path == drag));
        }
        for (;;) {
            sample();
            std::erase_if(remaining, [&](auto key) {
                auto cell = data.lookup(key);
                if (cell.event)
                    KJ_REQUIRE(cell.event->ingestion_id == key.ingestion_id);
                return bool(cell.event);
            });
            if (earliest < 0 && remaining.size() < missing)
                earliest = milliseconds(last);
            if (full < 0 && remaining.empty()) {
                full = milliseconds(last);
                retrieval = milliseconds(activation);
            }
            if (!data.outstanding())
                break;
            c.onChange().wait(w);
        }
        KJ_REQUIRE(remaining.empty(), "Final viewport incomplete", int(policy), int(trace.path));
        until(f.io, [&] { return metrics.usage.ordinary.load() == 0; });
        const auto stats = data.stats();
        auto retained = data.usage();
        if (trial >= 0)
            std::cout << int(trace.path) << ' ' << trace.rows << ' ' << trace.interval << ' ' << trace.delay
                      << ' ' << int(policy) << ' ' << trial << ' ' << hits << ' ' << missing << ' '
                      << std::chrono::duration<double, std::milli>(activation - last).count() << ' '
                      << earliest << ' ' << full << ' ' << retrieval << ' ' << metrics.eventCalls - calls << ' '
                      << metrics.eventPositions - ids << ' ' << stats.prefetched - stats.displayed << ' '
                      << stats.cancelled << ' ' << stats.obsolete << ' ' << retained.bytes + retained.overflowBytes
                      << ' ' << peak << ' ' << positions << std::endl;
    }
} // namespace

int main()
try {
    Fixture fixture;
    std::cout << std::fixed << std::setprecision(3)
              << "trace rows interval delay policy trial hits missing settle first full retrieval calls ids "
                 "unused cancelled obsolete localBytes peakJobs peakIds\n";
    run(fixture, traces[3], symmetric, -1);
    for (int trial = 0; trial < 3; ++trial)
        for (auto trace : traces)
            for (auto policy : {visible, symmetric, directional, preview})
                run(fixture, trace, policy, trial);
} catch (const kj::Exception& error) {
    std::cerr << error.getDescription().cStr() << std::endl;
    return 1;
}
