// File: tests/benchmarks/prefetch.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/viewer/viewport.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#ifdef __linux__
#include <sys/resource.h>
#endif

namespace {
    using namespace logweaver::impl::viewer;
    using Clock = std::chrono::steady_clock;
    using Samples = std::vector<double>;
    uint64_t checksum{};

    double elapsed(Clock::time_point start)
    {
        return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
    }

    void print(Samples values)
    {
        std::sort(values.begin(), values.end());
        const auto n = values.size();
        std::cout << ' ' << (values[n / 2 - 1] + values[n / 2]) / 2 << ' ' << values[(95 * n - 1) / 100];
    }

    enum class Pattern { slide, oldHistory, late, tail, rapid, pressure };

    void measure(ChronologicalIndex& index, size_t rows, bool mixed, Pattern pattern)
    {
        ViewportCache cache;
        Samples plan, admission, paint;
        auto initial = index.size();
        auto anchor = index.capture(initial / 3, 0);
        auto nextId = int64_t(initial);
        size_t peak{}, placeholders{};
        for (size_t step = 0; step < 24; ++step) {
            auto first = initial / 3 + step * 10;
            if (pattern == Pattern::oldHistory || pattern == Pattern::late || pattern == Pattern::tail) {
                ++nextId;
                int64_t time = pattern == Pattern::late ? anchor.key.time.ns + 1 : nextId * 10;
                index.insert({{nextId, {time}}});
                first = pattern == Pattern::tail ? index.size() - rows : index.resolve(anchor)->row;
            }
            auto start = Clock::now();
            if (pattern == Pattern::rapid) {
                for (size_t i = 0; i < 8; ++i) {
                    cache.update(index, (step * 8 + i) * 3000, rows);
                    while (cache.next()) {} // Obsolete before the synthetic source replies.
                }
            }
            cache.update(index, first, rows);
            auto planning = elapsed(start);
            double accept{};
            for (;;) {
                start = Clock::now();
                auto job = cache.next();
                planning += elapsed(start);
                if (!job)
                    break;
                std::vector<logweaver::impl::query::EventResult> results;
                for (auto id : job->ids) {
                    auto event = std::make_shared<logweaver::impl::query::RetrievedEvent>();
                    event->ingestion_id = id;
                    event->time.ns = pattern == Pattern::late && size_t(id) > initial ? anchor.key.time.ns + 1 : id * 10;
                    size_t length = mixed ? (id % 100 == 0 ? 16384 : id % 10 == 0 ? 4096 : 96) : 48;
                    if (pattern == Pattern::pressure)
                        length = 384 * 1024;
                    event->message.resize(length, 'e');
                    results.push_back({id, std::move(event)});
                }
                start = Clock::now();
                cache.complete(job->ticket, results);
                accept += elapsed(start);
                auto u = cache.usage();
                peak = std::max(peak, u.bytes + u.overflowBytes);
            }
            if (step < 4)
                continue;
            plan.push_back(planning);
            admission.push_back(accept);
            start = Clock::now();
            for (int pass = 0; pass < 100; ++pass) {
                for (size_t i = first; i < first + rows; ++i) {
                    auto cell = cache.lookup(index[i]);
                    if (cell.event)
                        checksum += cell.event->ingestion_id;
                    else if (!pass)
                        ++placeholders;
                }
            }
            paint.push_back(elapsed(start) / 100);
        }
        if (pattern != Pattern::pressure && placeholders)
            throw std::logic_error("Incomplete synthetic viewport");
        auto stats = cache.stats();
        std::cout << initial << ' ' << rows << ' ' << mixed << ' ' << int(pattern);
        print(plan);
        print(admission);
        print(paint);
        std::cout << ' ' << peak << ' ' << stats.cancelled << ' ' << placeholders << std::endl;
    }
} // namespace

int main()
{
    std::cout << "N rows mixed pattern plan_us p95 accept_us p95 paint_us p95 peak_bytes cancelled unavailable\n";
    for (int64_t n : {100000, 1000000, 10000000}) {
        ChronologicalIndex index({1, 2});
        std::vector<EventIndexEntry> base;
        base.reserve(n);
        for (Id i = 1; i <= n; ++i)
            base.push_back({i, {i * 10}});
        index.insert(std::move(base));
        for (size_t rows : {50, 100, 200})
            for (bool mixed : {false, true})
                measure(index, rows, mixed, Pattern::slide);
        if (n == 1000000) {
            for (auto mode : {Pattern::rapid, Pattern::pressure, Pattern::oldHistory, Pattern::tail, Pattern::late})
                measure(index, 100, true, mode);
        }
    }
#ifdef __linux__
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0)
        std::cout << "# peak_KiB " << usage.ru_maxrss << '\n';
#endif
    std::cout << "# checksum " << checksum << '\n';
}
