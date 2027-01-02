// File: tests/rpc/prefetch.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "support.hpp"
#include <algorithm>
#include <iostream>
#include <set>
#ifdef __linux__
#include <sys/resource.h>
#endif

using namespace logweaver::impl;
using namespace logweaver::impl::rpc;
using Clock = std::chrono::steady_clock;
using Samples = std::vector<double>;

namespace {
    enum Policy { shared, local, symmetric, directional };
    enum Trace { one, ten, page, reverse, jump, incident, overlapping, unrelated, rapid };

    double micros(Clock::time_point start)
    {
        return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
    }

    void print(Samples samples)
    {
        std::sort(samples.begin(), samples.end());
        auto n = samples.size();
        std::cout << ' ' << (samples[n / 2 - 1] + samples[n / 2]) / 2 << ' ' << samples[(95 * n - 1) / 100];
    }

    void run(Session& session, kj::WaitScope& w, DatabaseState state, const viewer::ChronologicalIndex& index,
             bool mixed, size_t rows, Policy policy, Trace trace)
    {
        auto cache = std::make_shared<EventCache>();
        size_t tabs = trace == unrelated ? 4 : trace == overlapping ? 2 : 1;
        std::vector<std::unique_ptr<Tab>> owners;
        std::vector<ViewportController*> controllers;
        for (size_t i = 0; i < tabs; ++i) {
            auto& tab = owners.emplace_back(std::make_unique<Tab>(all, 100, 0, q::Direction::ascending, cache));
            tab->reconnect(state);
            if (policy != shared) {
                viewer::ViewportLimits config;
                config.screens = policy == local ? 0 : 2;
                config.directional = policy == directional;
                controllers.push_back(&tab->openViewport(config));
            }
        }
        size_t hits{}, total{}, calls{}, positions{}, cancelled{}, useful{}, unused{}, normal{}, overflow{};
        Samples first, full;
        for (size_t step = 0; step < 24; ++step) {
            for (size_t t = 0; t < tabs; ++t) {
                size_t start = 3000;
                switch (trace) {
                case one: start += step; break;
                case ten: start += step * 10; break;
                case page: start += step * rows; break;
                case reverse: start += (step <= 12 ? step : 24 - step) * 20; break;
                case rapid:
                case jump: start += (step * 3727) % 90000; break;
                case incident: start += step % 3 * 50; break;
                case overlapping: start += step * 10 + t * rows / 2; break;
                case unrelated: start += step * 100 + t * 20000; break;
                }
                auto begin = Clock::now();
                double early = -1, complete = -1;
                if (policy == shared) {
                    Ids ids;
                    size_t cached{};
                    for (size_t i = start; i < start + rows; ++i) {
                        auto id = index[i].ingestion_id;
                        ids.push_back(id);
                        if (owners[t]->cached(state.database_id, id))
                            ++cached;
                    }
                    hits += cached;
                    if (cached)
                        early = micros(begin);
                    if (cached < rows) {
                        ++calls;
                        positions += rows - cached;
                        auto view = owners[t]->lookup(session, ids).wait(w);
                        auto& results = std::get<q::EventBatch>(view.result).results;
                        for (size_t i = 0; i < rows; ++i)
                            KJ_REQUIRE(results[i].event != nullptr && results[i].event->ingestion_id == ids[i]);
                    }
                    complete = micros(begin);
                    if (early < 0)
                        early = complete;
                } else {
                    auto& c = *controllers[t];
                    if (trace == rapid) {
                        for (size_t j = 0; j < 8; ++j)
                            c.update(session, index, 1200 * (1 + j), rows, viewer::Motion::jump);
                        c.update(session, index, start, rows, viewer::Motion::jump);
                    } else {
                        c.update(session, index, start, rows);
                    }
                    bool initial = true;
                    for (;;) {
                        size_t ready{};
                        for (size_t i = start; i < start + rows; ++i) {
                            auto row = c.data().lookup(index[i]);
                            if (row.event) {
                                KJ_REQUIRE(row.event->ingestion_id == index[i].ingestion_id);
                                ++ready;
                            }
                        }
                        if (initial)
                            hits += ready;
                        initial = false;
                        if (early < 0 && ready)
                            early = micros(begin);
                        if (complete < 0 && ready == rows)
                            complete = micros(begin);
                        if (!c.data().outstanding())
                            break;
                        c.onChange().wait(w);
                    }
                    KJ_REQUIRE(complete >= 0);
                }
                total += rows;
                if (step >= 4) {
                    first.push_back(early);
                    full.push_back(complete);
                }
            }
        }
        std::set<const q::RetrievedEvent*> unique;
        for (size_t i = 0; i < index.size(); ++i) {
            if (auto body = owners.front()->cached(state.database_id, index[i].ingestion_id))
                unique.insert(body.get());
            for (auto c : controllers)
                if (auto body = c->data().lookup(index[i]).event)
                    unique.insert(body.get());
        }
        size_t bytes{};
        for (auto body : unique)
            bytes += viewer::bodyBytes(*body);
        for (auto c : controllers) {
            calls += c->rpcCalls();
            positions += c->rpcPositions();
            auto stats = c->data().stats();
            cancelled += stats.cancelled;
            useful += stats.displayed;
            unused += stats.prefetched - stats.displayed;
            normal += c->data().usage().bytes;
            overflow += c->data().usage().overflowBytes;
        }
        std::cout << mixed << ' ' << rows << ' ' << policy << ' ' << trace;
        print(first);
        print(full);
        std::cout << ' ' << hits << ' ' << total << ' ' << calls << ' ' << positions << ' ' << cancelled
                  << ' ' << useful << ' ' << unused << ' ' << cache->bytes() << ' ' << normal
                  << ' ' << overflow << ' ' << bytes << std::endl;
    }
} // namespace

int main()
try {
    std::cout << "mixed rows policy trace first_us p95 full_us p95 hits total calls positions cancelled "
                 "useful unused shared local overflow unique\n";
    for (bool mixed : {false, true}) {
        Files db;
        auto state = db.seed(100000, true);
        if (mixed)
            daemon::Sql(db.file).exec("UPDATE events SET message=CASE WHEN ingestion_id%100=0 THEN printf('%016384d',1) "
                                      "WHEN ingestion_id%10=0 THEN printf('%04096d',1) ELSE printf('%096d',1) END");
        auto io = kj::setupAsyncIo();
        Publisher pub(state);
        Server server(io, db.file, pub);
        Session session(io);
        KJ_REQUIRE(session.connect(server.start()) == state);
        viewer::ChronologicalIndex index(state.database_id);
        std::vector<q::EventIndexEntry> entries;
        for (int64_t i = 1; i <= state.last_ingestion_id; ++i)
            entries.push_back({i, {i}});
        index.insert(std::move(entries));
        for (auto policy : {shared, local, symmetric, directional}) {
            for (size_t rows : {50, 100, 200})
                run(session, io.waitScope, state, index, mixed, rows, policy, ten);
            if (mixed && policy == symmetric)
                run(session, io.waitScope, state, index, true, 100, policy, rapid);
            if (mixed)
                for (auto trace : {one, page, reverse, jump, incident, overlapping, unrelated})
                    run(session, io.waitScope, state, index, mixed, 100, policy, trace);
        }
    }
#ifdef __linux__
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0)
        std::cout << "# peak_KiB " << usage.ru_maxrss << std::endl;
#endif
} catch (const kj::Exception& e) {
    std::cerr << e.getDescription().cStr() << std::endl;
    return 1;
}
