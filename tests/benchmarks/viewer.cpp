// File: tests/benchmarks/viewer.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/viewer/chronologicalindex.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#ifdef __linux__
#include <sys/resource.h>
#endif

// Synthetic, single-threaded, optional Release experiment. No test thresholds.
namespace {
    using namespace logweaver::impl::viewer;
    using Entry = EventIndexEntry;
    using Entries = std::vector<Entry>;
    using Clock = std::chrono::steady_clock;
    using Samples = std::vector<double>;
    constexpr ChronologicalLess earlier{};
    constexpr int trials = 20;
    std::mt19937_64 rng(20270102);
    uint64_t checksum{};

    void require(bool ok)
    {
        if (!ok)
            throw std::logic_error("Unexpected benchmark state");
    }

    template<class F>
    double time_us(F run)
    {
        const auto start = Clock::now();
        run();
        return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
    }

    struct Run {
        int64_t n, b;
        // Events spaced at 2*b per second. IDs 1..n belong to the base.
        Entry event(int64_t position, int64_t id) const
        {
            return {id, {position * (500000000 / b)}};
        }

        Entries base() const
        {
            Entries v;
            v.reserve(n);
            for (int64_t i = 0; i < n; ++i)
                v.push_back(event(i, i + 1));
            return v;
        }

        void report(const std::string& label, Samples times, size_t capacity, size_t moved) const
        {
            std::sort(times.begin(), times.end());
            const auto count = times.size();
            const auto median = (times[count / 2] + times[(count - 1) / 2]) / 2;
            std::cout << n << ' ' << b << ' ' << label << ' ' << count << ' ' << median << ' '
                      << times[(95 * count - 1) / 100] << ' ' << times.back() << ' '
                      << capacity << ' ' << moved << std::endl;
        }

        void initial() const
        {
            Samples ordered, growth;
            size_t capacity{}, initialCapacity{};
            for (int trial = -1; trial < trials; ++trial) {
                ChronologicalIndex index({1, 1});
                auto batch = base();
                auto elapsed = time_us([&] { index.insert(std::move(batch)); });
                if (trial >= 0)
                    ordered.push_back(elapsed);
                require(index.size() == size_t(n));
                initialCapacity = index.capacity();
                batch.clear();
                for (int64_t i = 0; i < b; ++i)
                    batch.push_back(event(n + i, n + i + 1));
                elapsed = time_us([&] { index.insert(std::move(batch)); });
                capacity = index.capacity();
                if (trial >= 0)
                    growth.push_back(elapsed);
            }
            report("initial", ordered, initialCapacity, 0);
            report("grow", growth, capacity, capacity == initialCapacity ? 0 : n / 2);
        }

        void sustained() const
        {
            ChronologicalIndex index({1, 1});
            index.insert(base());
            Samples times, growth;
            size_t moved{};
            for (int update = 0; update < 100; ++update) {
                Entries page;
                const auto first = n + update * b;
                for (int64_t i = first; i < first + b; ++i)
                    page.push_back(event(i, i + 1));
                auto capacity = index.capacity();
                auto elapsed = time_us([&] { index.insert(std::move(page)); });
                if (capacity != index.capacity()) {
                    growth.push_back(elapsed);
                    moved += first - n / 2;
                }
                times.push_back(elapsed);
            }
            report("sustained", times, index.capacity(), moved);
            report("reallocations", growth, index.capacity(), moved);
        }

        // Single-vector baseline for strictly disjoint, ordered extensions.
        // Includes the same input checks, no timed preparation of spare space.
        void single() const
        {
            auto v = base();
            v.reserve(n + 2 * b);
            auto page = [&](bool older) {
                Entries batch;
                for (int64_t i = 0; i < b; ++i)
                    batch.push_back(event(older ? i - b : n + i, n + 1 + i + (older ? b : 0)));
                return batch;
            };
            for (int mode = 0; mode < 3; ++mode) {
                Samples times;
                for (int trial = -1; trial < trials; ++trial) {
                    auto past = page(true), future = page(false);
                    auto add = [&](Entries batch) {
                        for (auto e : batch)
                            require(e.ingestion_id > 0);
                        require(std::is_sorted(batch.begin(), batch.end(), earlier));
                        require(std::unique(batch.begin(), batch.end()) == batch.end());
                        auto pos = earlier(batch.back(), v.front()) ? v.begin() : v.end();
                        if (pos == v.end())
                            require(earlier(v.back(), batch.front()));
                        v.insert(pos, batch.begin(), batch.end());
                    };
                    auto elapsed = time_us([&] {
                        if (mode != 1)
                            add(std::move(past));
                        if (mode != 0)
                            add(std::move(future));
                    });
                    if (trial >= 0)
                        times.push_back(elapsed);
                    if (mode != 0)
                        v.resize(v.size() - b);
                    if (mode != 1)
                        v.erase(v.begin(), v.begin() + b);
                    require(v.front().ingestion_id == 1 && v.back().ingestion_id == n);
                }
                report(mode == 0 ? "singleBack" : mode == 1 ? "singleNext" : "singlePair",
                       times, v.capacity(), mode == 1 ? 0 : n);
            }
        }

        void reads(const ChronologicalIndex& index) const
        {
            constexpr size_t repeats = 10000;
            std::vector<size_t> rows;
            std::vector<Anchor> anchors;
            for (size_t i = 0; i < repeats; ++i) {
                rows.push_back(rng() % n);
                anchors.push_back(index.capture(rows.back(), 12));
            }
            auto measure = [&](const char* label, auto action) {
                Samples times;
                for (int trial = -1; trial < trials; ++trial) {
                    auto elapsed = time_us([&] {
                        for (size_t i = 0; i < repeats; ++i)
                            checksum += action(i);
                    });
                    if (trial >= 0)
                        times.push_back(elapsed / repeats);
                }
                report(label, times, index.capacity(), 0);
            };
            measure("row", [&](size_t i) { return index[rows[i]].ingestion_id; });
            measure("find", [&](size_t i) { return *index.find(anchors[i].key); });
            measure("anchor", [&](size_t i) { return index.resolve(anchors[i])->row; });
            std::array<Entry, 100> window;
            auto fetch = [&](size_t pos) {
                index.copy(pos, window);
                return window.back().ingestion_id;
            };
            measure("window", [&](size_t i) { return fetch(rows[i] % (n - 99)); });
            measure("cross", [&](size_t) { return fetch(index.past_size() - 50); });
        }

        void steady() const
        {
            ChronologicalIndex index({1, 1});
            index.insert(base());
            Entries past, future;
            for (int64_t i = 0; i < b; ++i) {
                past.push_back(event(i - b, n + b + i + 1));
                future.push_back(event(n + i, n + i + 1));
            }
            index.insert(past);
            index.insert(future);
            index.erase(past);
            index.erase(future);
            const auto capacity = index.capacity();
            if (b == 5000)
                reads(index);

            // Restore the same original materialization outside each timer.
            auto measure = [&](const std::string& label, const Entries& input, bool pair = false) {
                Samples sort, merge, total, remove;
                auto sorted = input;
                std::sort(sorted.begin(), sorted.end(), earlier);
                const auto split = std::lower_bound(sorted.begin(), sorted.end(), *index.pivot(), earlier);
                size_t shifted{};
                if (split != sorted.begin())
                    shifted += index.lower_bound(split[-1]); // Earlier keys form the physical suffix.
                if (split != sorted.end())
                    shifted += index.size() - index.lower_bound(*split);
                if (label == "back" || label == "next" || pair)
                    require(shifted == 0);
                const bool disorder = sorted != input;
                for (int trial = -1; trial < trials; ++trial) {
                    auto record = [&](Samples& samples, auto action) {
                        const auto elapsed = time_us(action);
                        if (trial >= 0)
                            samples.push_back(elapsed);
                    };
                    auto batch = input;
                    if (disorder) {
                        record(sort, [&] { std::sort(batch.begin(), batch.end(), earlier); });
                        record(merge, [&] { index.insert(std::move(batch)); });
                        index.erase(sorted);
                        batch = input;
                    }
                    auto second = pair ? future : Entries{};
                    record(total, [&] {
                        index.insert(std::move(batch));
                        if (pair)
                            index.insert(std::move(second));
                    });
                    require(index.size() == size_t(n) + input.size() + (pair ? future.size() : 0));
                    if (pair)
                        index.erase(future);
                    batch = input;
                    record(remove, [&] {
                        if (batch.size() == 1)
                            index.erase_one(batch.front());
                        else
                            index.erase(std::move(batch));
                    });
                    require(index.capacity() == capacity && index.size() == size_t(n));
                }
                report(label, total, capacity, shifted);
                if (disorder) {
                    report(label + "Sort", sort, capacity, 0);
                    report(label + "Sorted", merge, capacity, shifted);
                }
                if (label == "late" || label == "uniform")
                    report(label + "Erase", remove, capacity, shifted);
            };
            measure("back", past);
            measure("next", future);
            measure("pair", past, true);
            for (int ms : {100, 1000, 5000, 60000}) {
                auto delayed = future;
                for (auto& e : delayed)
                    e.time.ns -= static_cast<int64_t>(rng() % (int64_t(ms) * 1000000));
                measure("delay" + std::to_string(ms), delayed);
            }
            auto mixed = future;
            mixed.back() = event(n / 2, mixed.back().ingestion_id);
            measure("late", {mixed.back()});
            measure("mixed", mixed);
            for (auto& e : mixed)
                e = event(rng() % n, e.ingestion_id);
            measure("uniform", mixed);
        }
    };
} // namespace

int main()
{
    std::cout << "N B operation samples median_us p95_us max_us capacity_entries shifted_entries\n";
    for (auto n : {100000, 1000000, 10000000}) {
        for (auto b : {100, 1000, 5000, 10000, 100000}) {
            if (n != 1000000 && b != 5000)
                continue;
            Run run{n, b};
            if (b == 5000)
                run.initial();
            run.sustained();
            run.single();
            run.steady();
        }
#ifdef __linux__
        rusage usage{};
        if (getrusage(RUSAGE_SELF, &usage) == 0)
            std::cout << "# cumulative peak KiB through " << n << ' ' << usage.ru_maxrss << std::endl;
#endif
    }
    std::cout << "# checksum " << checksum << '\n';
}
