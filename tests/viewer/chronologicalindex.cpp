// File: tests/viewer/chronologicalindex.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/viewer/chronologicalindex.hpp"

#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <map>
#include <new>
#include <random>
#include <stdexcept>

// This executable alone injects failures during the two reservations.
static thread_local int failAfter = -1;

void* operator new(std::size_t size)
{
    if (failAfter == 0) {
        failAfter = -1;
        throw std::bad_alloc{};
    }
    if (failAfter > 0)
        --failAfter;
    if (auto ptr = std::malloc(size ? size : 1))
        return ptr;
    throw std::bad_alloc{};
}
void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
    try {
        return ::operator new(size);
    } catch (...) {
        return nullptr;
    }
}
void operator delete(void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }


namespace logweaver::impl::viewer {
    namespace {
        using Entry = EventIndexEntry;
        using Entries = std::vector<Entry>;
        using Row = std::optional<std::size_t>;
        constexpr Uuid database{1, 2};
        constexpr Entry first{1, {INT64_MIN}}, last{INT64_MAX, {INT64_MAX}};
        constexpr auto before = [](Entry a, Entry b) {
            return std::pair{a.time.ns, a.ingestion_id} < std::pair{b.time.ns, b.ingestion_id};
        };

        struct Oracle {
            ChronologicalIndex index{database};
            Entries rows;
            std::optional<Entry> pivot;
            std::map<int64_t, int64_t> times;

            void search(Entry key) const
            {
                const size_t lo = std::lower_bound(rows.begin(), rows.end(), key, before) - rows.begin();
                const size_t hi = std::upper_bound(rows.begin(), rows.end(), key, before) - rows.begin();
                EXPECT_EQ(index.lower_bound(key), lo);
                EXPECT_EQ(index.upper_bound(key), hi);
                EXPECT_EQ(index.find(key), lo == hi ? Row{} : Row{lo});
                EXPECT_EQ(index.predecessor(key), lo ? Row{lo - 1} : Row{});
                EXPECT_EQ(index.successor(key), hi == rows.size() ? Row{} : Row{hi});
            }

            void check() const
            {
                ASSERT_EQ(index.size(), rows.size());
                EXPECT_EQ(index.empty(), rows.empty());
                EXPECT_EQ(index.pivot(), pivot);
                EXPECT_GE(index.capacity(), index.size());
                if (pivot)
                    search(*pivot);
                search(first);
                search(last);
                search({55, {0}});
                Entries window(rows.size());
                index.copy(0, window);
                EXPECT_EQ(window, rows);
                for (size_t i = 0; i < rows.size(); ++i) {
                    EXPECT_EQ(index[i], rows[i]);
                    EXPECT_EQ(index.at(i), rows[i]);
                    EXPECT_EQ(i < index.past_size(), pivot && before(rows[i], *pivot));
                    search(rows[i]);
                }
            }

            void add(const Entries& batch)
            {
                const auto old = rows.size();
                for (auto e : batch) {
                    ASSERT_EQ(times.emplace(e.ingestion_id, e.time.ns).first->second, e.time.ns);
                    rows.push_back(e);
                }
                std::sort(rows.begin(), rows.end(), before);
                rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
                if (!pivot && !rows.empty())
                    pivot = rows[rows.size() / 2];
                EXPECT_EQ(index.insert_copy(batch), rows.size() - old);
                check();
            }

            void remove(Entries batch)
            {
                const auto old = rows.size(), capacity = index.capacity();
                std::erase_if(rows, [&](Entry e) { return std::find(batch.begin(), batch.end(), e) != batch.end(); });
                const size_t count = batch.size() == 1 ? index.erase_one(batch.front()) : index.erase(batch);
                EXPECT_EQ(count, old - rows.size());
                EXPECT_EQ(index.capacity(), capacity);
                check();
            }
        };

        TEST(Chronological, EmptyAndSingle)
        {
            Oracle o;
            o.add({});
            o.remove({});
            EXPECT_THROW(o.index.at(0), std::out_of_range);
            EXPECT_THROW(o.index.capture(0, 1), std::out_of_range);
            o.add({last});
            o.remove({last});
            o.add({first});
            EXPECT_EQ(o.index.past_size(), 1u);
            o.remove({last});
        }

        TEST(Chronological, TiesExtremesAndWindow)
        {
            Oracle o;
            o.add({last, {7, {0}}, {6, {0}}, {5, {0}}, {2, {-1}}, first});
            EXPECT_EQ(o.index.pivot(), (Entry{6, {0}}));
            o.add({{4, {0}}, {8, {0}}, first, {8, {0}}, last});
            std::array<Entry, 3> out{};
            o.index.copy(o.index.past_size() - 1, out);
            EXPECT_EQ(Entries(out.begin(), out.end()), (Entries{{5, {0}}, {6, {0}}, {7, {0}}}));
            EXPECT_THROW(o.index.copy(SIZE_MAX, out), std::out_of_range);
            EXPECT_THROW(o.index.copy(o.index.size() - 2, out), std::out_of_range);
            o.index.copy(o.index.size(), {});
            o.remove({*o.pivot});
            o.remove({last, {8, {0}}, {7, {0}}, last});
            EXPECT_EQ(o.index.past_size(), o.index.size());
            o.remove(o.rows);
            o.add({last, first});
        }

        TEST(Chronological, OutwardBatchesAndInteriorReplays)
        {
            Oracle o;
            o.add({{2, {-10}}, {3, {0}}, {4, {10}}});
            int64_t id = 5;
            for (int64_t i = 2; i <= 96; ++i) {
                if (i < 32 || i >= 64)
                    o.add({{id++, {10 * i}}, {id++, {10 * i + 1}}});
                if (i >= 32)
                    o.add({{id++, {-10 * i}}, {id++, {-10 * i - 1}}});
            }
            const Entries mixed{{id++, {959}}, {id++, {-1}}, {id++, {-900}}, {id++, {1}}, {id++, {1}}};
            o.add(mixed);
            o.add(mixed);
            o.add({first, {id++, {962}}, last});
            o.remove(mixed);
            o.remove(mixed);
        }

        TEST(Chronological, Differential)
        {
            for (auto seed : {42u, 20270102u, 0x5eedbeefu}) {
                SCOPED_TRACE(seed);
                std::mt19937 rng(seed);
                Oracle o;
                auto sample = [&]() -> Entry {
                    const int64_t id = 1 + rng() % 400;
                    return {id, {(id * 71) % 31 - 15}};
                };
                for (int step = 0; step < 500; ++step) {
                    SCOPED_TRACE(step);
                    Entries batch(1 + rng() % 22);
                    std::generate(batch.begin(), batch.end(), sample);
                    switch (rng() % 3) {
                    case 0: o.add(batch); break;
                    case 1: o.remove(batch); break;
                    default:
                        for (auto key : batch)
                            o.search(key);
                        o.check();
                    }
                }
            }
        }

        TEST(Chronological, SelectionLifetimeAndFollowTail)
        {
            ChronologicalIndex index(database), other(database);
            const Entries original{{1, {1}}, {3, {3}}, {5, {5}}};
            index.insert(original);
            other.insert(original);
            auto anchor = index.capture(1, -13);
            EXPECT_EQ(*anchor.selection, database);
            EXPECT_FALSE(other.resolve(anchor));
            index.insert({{7, {-1}}, {2, {2}}, {4, {4}}, {6, {6}}});
            EXPECT_EQ(index.resolve(anchor), (Placement{3, -13, false}));
            EXPECT_EQ(index.resolve(anchor, true), (Placement{6, 0, true}));
            index.erase_one({3, {3}});
            EXPECT_EQ(index.resolve(anchor), (Placement{3, -13, false}));
            EXPECT_EQ(index.at(3).ingestion_id, 4);
            index.erase({{4, {4}}, {5, {5}}, {6, {6}}});
            EXPECT_EQ(index.resolve(anchor), (Placement{2, -13, false}));
            index.erase({{1, {1}}, {2, {2}}, {7, {-1}}});
            EXPECT_FALSE(index.resolve(anchor));
            EXPECT_FALSE(index.resolve(anchor, true));
            auto capacity = index.capacity();
            index.clear();
            EXPECT_EQ(index.capacity(), capacity);
            EXPECT_FALSE(index.pivot());
            index.insert({last});
            EXPECT_EQ(index.pivot(), last);
            EXPECT_FALSE(index.resolve(anchor));
            auto saved = index.capture(0, 0);
            for (Uuid next : {database, Uuid{9, 1}}) {
                index.reset(next);
                EXPECT_EQ(index.capacity(), 0u);
                EXPECT_FALSE(index.pivot());
                index.insert({last});
                EXPECT_FALSE(index.resolve(saved, true));
                saved = index.capture(0, 0);
                EXPECT_EQ(*saved.selection, next);
            }
        }

        TEST(Chronological, NumericLimitsAndInvalidInput)
        {
            for (size_t limit : {size_t{INT32_MAX} / 16, size_t{PTRDIFF_MAX}, SIZE_MAX}) {
                EXPECT_EQ(detail::checked_count(limit - 1, 1, limit), limit);
                EXPECT_THROW(detail::checked_count(limit, 1, limit), std::length_error);
                EXPECT_THROW(detail::checked_count(1, SIZE_MAX, limit), std::length_error);
            }
            EXPECT_THROW(ChronologicalIndex(Uuid{}), std::invalid_argument);
            Oracle o;
            o.add({first, last});
            EXPECT_THROW(o.index.insert({{2, {2}}, {0, {0}}}), std::invalid_argument);
            EXPECT_THROW(o.index.erase({first, {-1, {0}}}), std::invalid_argument);
            EXPECT_THROW(o.index.reset({}), std::invalid_argument);
            o.check();
        }

        TEST(Chronological, EitherReservationCanFail)
        {
            for (bool populated : {false, true}) {
                for (int failure : {0, 1}) {
                    Oracle o;
                    if (populated)
                        o.add({{2, {-1}}, {3, {0}}});
                    Entries batch{first, last, {4, {-2}}, {5, {1}}};
                    bool failed = false;
                    failAfter = failure;
                    try {
                        o.index.insert(std::move(batch));
                    } catch (const std::bad_alloc&) {
                        failed = true;
                    }
                    failAfter = -1;
                    EXPECT_TRUE(failed);
                    o.check();
                    o.add({first, last});
                }
            }
        }
    } // namespace
} // namespace logweaver::impl::viewer
