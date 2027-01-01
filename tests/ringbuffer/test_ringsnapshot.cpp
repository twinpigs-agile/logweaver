// File: tests/ringbuffer/test_ringsnapshot.cpp
// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include "storage_fixture.hpp"

#include <array>
#include <random>
#include <string>
#include <vector>


namespace logweaver::impl {

    namespace {

        using Memory = std::vector<std::byte>;
        using Counters = std::vector<counter_t>;
        constexpr auto header = RecordHeader::serialized_size;
        constexpr auto unit = header + 1;
        constexpr auto padding = 17u;
        constexpr auto capacity = 6 * unit + padding;
        constexpr auto guard = std::byte{0xA5};
        constexpr std::array<std::uint64_t, 2> sizes{
            RingHeader::serialized_size + capacity, RingBuffer::minimum_size
        };

        static_assert(std::ranges::view<RingSnapshot>);
        static_assert(std::ranges::borrowed_range<RingSnapshot>);
        static_assert(std::ranges::bidirectional_range<const RingSnapshot>);
        static_assert(std::ranges::bidirectional_range<decltype(RingSnapshot{}.newest_first())>);
        static_assert(std::same_as<std::ranges::range_reference_t<RingSnapshot>, Record>);


        template<std::ranges::input_range Range>
        Counters collect(Range&& range)
        {
            Counters result;
            for (auto record : range)
                result.push_back(record.counter());
            return result;
        }


        void check(const RingSnapshot& snapshot, const Counters& expected, ReadCursor cursor)
        {
            EXPECT_EQ(snapshot.size(), expected.size());
            EXPECT_EQ(snapshot.cursor(), cursor);
            EXPECT_EQ(collect(snapshot), expected);
            EXPECT_EQ(collect(snapshot.oldest_first()), expected);
            const Counters reversed(expected.rbegin(), expected.rend());
            EXPECT_EQ(collect(snapshot.newest_first()), reversed);
            EXPECT_EQ(collect(snapshot | std::views::reverse), reversed);
            EXPECT_EQ(std::ranges::distance(snapshot.begin(), snapshot.end()), expected.size());
            if (!expected.empty()) {
                EXPECT_EQ((*--snapshot.end()).counter(), expected.back());
                EXPECT_EQ((*--snapshot.rend()).counter(), expected.front());
            }
        }


        class SnapshotTest : public ::testing::Test {

        protected:

            Memory memory = Memory(*RingBuffers::required_size(sizes));
            RingBuffers rings{memory};
            Memory output = Memory(capacity + 1, guard);

            void SetUp() override
            {
                ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
            }

            RingReader reader() { return *rings.buffer(0); }
            MutableBlob region() { return fixture::ring(MutableBlob{memory}, sizes, 0); }
            MutableBlob data() { return fixture::records(region()); }

            void append(int n)
            {
                for (int i = 0; i < n; ++i)
                    ASSERT_TRUE(rings.write(0, {.message = "x"}));
            }
        };

    } // namespace


    TEST_F(SnapshotTest, OFFSET_B_WrappedCopyAndExactFit)
    {
        ASSERT_TRUE(rings.write(1, {.utc_offset_minutes = 0}));
        auto exact = rings.buffer(1)->snapshot_after({}, output);
        ASSERT_TRUE(exact);
        ASSERT_EQ(exact.snapshot.validate(), RingError::none);
        EXPECT_EQ((*exact.snapshot.begin()).utc_offset_minutes(), 0);
        for (int i = 1; i <= 11; ++i)
            ASSERT_TRUE(rings.write(0, {.message = "x", .utc_offset_minutes = static_cast<std::int16_t>(i-9)}));
        auto copy = reader().snapshot_after({}, output);
        ASSERT_TRUE(copy);
        ASSERT_EQ(copy.snapshot.validate(), RingError::none);
        ASSERT_EQ(copy.snapshot.size(), 6u);
        append(6);
        for (const auto record : copy.snapshot)
            EXPECT_EQ(record.utc_offset_minutes(), static_cast<int>(record.counter()) - 10);
    }


    TEST_F(SnapshotTest, EmptySingletonAndCaughtUp)
    {
        const ReadCursor checkpoint{10, 42};
        auto empty = reader().snapshot_after(checkpoint, {});
        ASSERT_TRUE(empty);
        EXPECT_EQ(empty.bytes, 0u);
        EXPECT_EQ(empty.snapshot.validate(), RingError::none);
        check(empty.snapshot, {}, checkpoint);

        append(1);
        auto one = reader().snapshot_after({}, output);
        ASSERT_TRUE(one);
        EXPECT_TRUE(one.snapshot.full());
        EXPECT_EQ(one.bytes, unit);
        EXPECT_EQ(one.snapshot.cursor(), ReadCursor{});
        EXPECT_TRUE(one.snapshot.empty());
        ASSERT_EQ(one.snapshot.validate(), RingError::none);
        check(one.snapshot, {1}, {1, 0});
        EXPECT_EQ((*one.snapshot.begin()).prev(), 0u);
        EXPECT_EQ((*one.snapshot.begin()).next(), 0u);

        const auto before = output;
        for (auto saved : {ReadCursor{1, 0}, checkpoint, ReadCursor{invalid_offset, invalid_offset}}) {
            auto caught = reader().snapshot_after(saved, output);
            ASSERT_TRUE(caught);
            EXPECT_EQ(caught.bytes, 0u);
            EXPECT_EQ(caught.snapshot.validate(), RingError::none);
            check(caught.snapshot, {}, saved);
        }
        EXPECT_EQ(output, before);
    }


    TEST_F(SnapshotTest, InclusiveBoundaryCounterGapsAndIterators)
    {
        append(2);
        ASSERT_TRUE(rings.write(1, {}));
        append(1);
        ASSERT_TRUE(rings.write(1, {}));
        append(2);
        const ReadCursor saved{2, unit};
        const auto original = memory;
        auto result = reader().snapshot_after(saved, output);
        ASSERT_TRUE(result);
        EXPECT_EQ(result.bytes, 4 * unit);
        EXPECT_EQ(result.required_bytes, 0u);
        EXPECT_FALSE(result.snapshot.full());
        EXPECT_TRUE(std::ranges::equal(Blob{output}.first(result.bytes), data().subspan(unit, result.bytes)));
        EXPECT_EQ(output[result.bytes], guard);
        auto& snapshot = result.snapshot;
        check(snapshot, {}, saved);
        ASSERT_EQ(snapshot.validate(), RingError::none);
        check(snapshot, {4, 6, 7}, {7, 4 * unit});
        auto it = snapshot.cbegin();
        const auto first = *it++;
        EXPECT_EQ(first.raw().data(), output.data() + unit);
        EXPECT_EQ((*it--).counter(), 6u);
        EXPECT_EQ(it, snapshot.begin());
        auto reverse = snapshot.crbegin();
        EXPECT_EQ((*reverse++).counter(), 7u);
        EXPECT_EQ((*reverse--).counter(), 6u);
        EXPECT_EQ(reverse, snapshot.rbegin());
        EXPECT_EQ(first.message(), "x");
        EXPECT_EQ(collect(snapshot.newest_first() | std::views::take(2)), (Counters{7, 6}));
        EXPECT_EQ(memory, original);
    }


    TEST_F(SnapshotTest, PhysicalCopyKeepsWrapPaddingAndHolesAfterRepair)
    {
        append(8);
        data()[4 * unit + header] ^= std::byte{1}; // Lose 5 between 4 and 6.
        ASSERT_TRUE(rings.repair());
        std::ranges::fill(data().last(padding), guard);
        const auto original = memory;
        const ReadCursor saved{4, 3 * unit};
        auto result = reader().snapshot_after(saved, output);
        ASSERT_TRUE(result);
        EXPECT_FALSE(result.snapshot.full());
        EXPECT_EQ(result.bytes, 5 * unit + padding);
        EXPECT_TRUE(std::ranges::equal(Blob{output}.first(3 * unit + padding), data().subspan(3 * unit)));
        EXPECT_TRUE(std::ranges::equal(Blob{output}.subspan(3 * unit + padding, 2 * unit), data().first(2 * unit)));
        ASSERT_EQ(result.snapshot.validate(), RingError::none);
        check(result.snapshot, {6, 7, 8}, {8, unit});
        const auto first = *result.snapshot.begin();
        EXPECT_EQ(first.prev(), 2 * unit);
        EXPECT_EQ(first.next(), unit + padding);
        EXPECT_EQ(first.raw().data(), output.data() + 2 * unit);
        EXPECT_EQ(memory, original);

        // The hint can point directly into the discarded record. The copied
        // prefix is opaque when the counter boundary is reached before it.
        auto hole = reader().snapshot_after({6, 4 * unit + 1}, output);
        ASSERT_TRUE(hole);
        EXPECT_EQ(hole.bytes, 4 * unit + padding - 1);
        ASSERT_EQ(hole.snapshot.validate(), RingError::none);
        check(hole.snapshot, {7, 8}, {8, unit});
    }


    TEST_F(SnapshotTest, StaleOverwrittenHintRequiresFullCoverage)
    {
        append(1);
        const auto evicted = reader().begin().cursor();
        append(7); // Position zero now belongs to record 7.
        auto partial = reader().snapshot_after(evicted, output);
        ASSERT_TRUE(partial);
        EXPECT_FALSE(partial.snapshot.full());
        EXPECT_EQ(partial.bytes, 2 * unit);
        EXPECT_EQ(partial.snapshot.validate(), RingError::full_snapshot_required);
        check(partial.snapshot, {}, evicted);

        auto full = reader().snapshot_after({evicted.counter, invalid_offset}, output);
        ASSERT_TRUE(full);
        EXPECT_EQ(full.bytes, capacity);
        EXPECT_TRUE(full.snapshot.full());
        ASSERT_EQ(full.snapshot.validate(), RingError::none);
        check(full.snapshot, {3, 4, 5, 6, 7, 8}, {8, unit});
    }


    TEST_F(SnapshotTest, HintInsidePayloadNeverBecomesATraversalRoot)
    {
        append(5);
        auto result = reader().snapshot_after({3, unit + 1}, output);
        ASSERT_TRUE(result);
        EXPECT_EQ(result.bytes, 4 * unit - 1);
        ASSERT_EQ(result.snapshot.validate(), RingError::none);
        check(result.snapshot, {4, 5}, {5, 4 * unit});

        auto short_copy = reader().snapshot_after({2, unit + 1}, output);
        ASSERT_TRUE(short_copy);
        EXPECT_EQ(short_copy.snapshot.validate(), RingError::full_snapshot_required);
        check(short_copy.snapshot, {}, {2, unit + 1});
    }


    TEST_F(SnapshotTest, UnsuitableHintsUseFullInterval)
    {
        append(4);
        for (auto offset : Counters{0, 4 * unit, capacity - 1, capacity, invalid_offset}) {
            auto result = reader().snapshot_after({2, offset}, output);
            ASSERT_TRUE(result);
            EXPECT_TRUE(result.snapshot.full());
            EXPECT_EQ(result.bytes, 4 * unit);
            ASSERT_EQ(result.snapshot.validate(), RingError::none);
            check(result.snapshot, {3, 4}, {4, 3 * unit});
        }
    }


    TEST_F(SnapshotTest, ExactSizeOrNoWritesEvenAcrossWrap)
    {
        append(8);
        const auto original = memory;
        const auto probe = [&](ReadCursor committed, std::size_t needed) {
            const auto before = output;
            for (auto available : std::array<std::size_t, 3>{0, needed / 2, needed - 1}) {
                auto result = reader().snapshot_after(committed, MutableBlob{output}.first(available));
                EXPECT_EQ(result.error, RingError::buffer_too_small);
                EXPECT_EQ(result.bytes, 0u);
                EXPECT_EQ(result.required_bytes, needed);
                EXPECT_EQ(result.snapshot.cursor(), committed);
                EXPECT_TRUE(result.snapshot.empty());
                EXPECT_EQ(output, before);
            }
            auto exact = reader().snapshot_after(committed, MutableBlob{output}.first(needed));
            ASSERT_TRUE(exact);
            EXPECT_EQ(exact.bytes, needed);
            EXPECT_EQ(exact.required_bytes, 0u);
            ASSERT_EQ(exact.snapshot.validate(), RingError::none);
        };
        probe({5, 4 * unit}, 4 * unit + padding);
        probe({5}, capacity);
        probe({7, 0}, 2 * unit);
        EXPECT_EQ(reader().snapshot_after({}, region()).error, RingError::overlapping_source);
        EXPECT_EQ(memory, original);
    }


    TEST_F(SnapshotTest, CompletelyOverwrittenSourceBeforeValidation)
    {
        append(8);
        auto result = reader().snapshot_after({4, 3 * unit}, output);
        ASSERT_TRUE(result);
        std::ranges::fill(memory, std::byte{0xFF});

        ASSERT_EQ(result.snapshot.validate(), RingError::none);
        check(result.snapshot, {5, 6, 7, 8}, {8, unit});
        auto saved = result.snapshot.begin();
        result = {};
        EXPECT_EQ((*saved++).message(), "x");
        EXPECT_EQ((*saved).counter(), 6u);
    }


    TEST(SnapshotLifetimeTest, DestroyedStorageBeforeValidationAndIteration)
    {
        Memory destination(capacity);
        const auto acquire = [&] {
            Memory source(*RingBuffers::required_size(sizes));
            RingBuffers rings{source};
            EXPECT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
            EXPECT_TRUE(rings.write(0, {.message = "old"}));
            EXPECT_TRUE(rings.write(0, {.tag = "tag", .message = "kept", .format = "bin", .blob = as_blob("abc")}));
            EXPECT_TRUE(rings.write(0, {.message = "new"}));
            return rings.buffer(0)->snapshot_after({1}, destination);
        };
        auto result = acquire();
        ASSERT_TRUE(result);
        ASSERT_EQ(result.snapshot.validate(), RingError::none);
        check(result.snapshot, {2, 3}, {3, 2 * header + 3 + 3 + 4 + 3 + 3});
        const auto record = *result.snapshot.begin();
        EXPECT_EQ(record.tag(), "tag");
        EXPECT_EQ(record.message(), "kept");
        EXPECT_TRUE(std::ranges::equal(record.blob(), as_blob("abc")));
        EXPECT_EQ((*result.snapshot.rbegin()).message(), "new");
    }


    TEST_F(SnapshotTest, WatermarkCanExceedTheSurvivingTail)
    {
        append(5);
        data()[4 * unit + header] ^= std::byte{1};
        ASSERT_TRUE(rings.repair());
        ASSERT_EQ(RingBuffer{region()}.state()->counter, 5u);
        auto result = reader().snapshot_after({2, unit}, output);
        ASSERT_TRUE(result);
        ASSERT_EQ(result.snapshot.validate(), RingError::none);
        check(result.snapshot, {3, 4}, {4, 3 * unit});

        const ReadCursor saved{4, invalid_offset};
        auto caught = reader().snapshot_after(saved, output);
        ASSERT_TRUE(caught);
        ASSERT_EQ(caught.snapshot.validate(), RingError::none);
        check(caught.snapshot, {}, saved);
        const ReadCursor tail{4, 3 * unit};
        auto hinted = reader().snapshot_after(tail, output);
        ASSERT_TRUE(hinted);
        EXPECT_EQ(hinted.bytes, unit);
        ASSERT_EQ(hinted.snapshot.validate(), RingError::none);
        check(hinted.snapshot, {}, tail);
        append(1);
        auto next = reader().snapshot_after(saved, output);
        ASSERT_TRUE(next);
        ASSERT_EQ(next.snapshot.validate(), RingError::none);
        check(next.snapshot, {6}, {6, 4 * unit});
    }


    TEST_F(SnapshotTest, DamagedBoundaryIsCorruptionNotMissingCoverage)
    {
        append(6);
        const ReadCursor committed{3, 2 * unit};
        for (auto position : {2u, 3u, 5u}) {
            data()[position * unit + header] ^= std::byte{1};
            for (auto offset : {committed.offset, invalid_offset}) {
                ReadCursor saved{committed.counter, offset};
                auto result = reader().snapshot_after(saved, output);
                ASSERT_TRUE(result);
                EXPECT_EQ(result.snapshot.validate(), RingError::corrupted_record);
                check(result.snapshot, {}, saved);
            }
            data()[position * unit + header] ^= std::byte{1};
        }

        // Even full coverage stops at the committed boundary.
        data()[header] ^= std::byte{1};
        auto result = reader().snapshot_after({3}, output);
        ASSERT_TRUE(result);
        ASSERT_EQ(result.snapshot.validate(), RingError::none);
        check(result.snapshot, {4, 5, 6}, {6, 5 * unit});
    }


    TEST_F(SnapshotTest, BadLinksBoundsAndCounterOrderNeverPublishAPrefix)
    {
        append(6);
        const auto healthy = memory;
        const auto verify = [&](RingError error) {
            for (auto saved : {ReadCursor{2, unit}, ReadCursor{2}}) {
                auto result = reader().snapshot_after(saved, output);
                ASSERT_TRUE(result);
                EXPECT_EQ(result.snapshot.validate(), error);
                check(result.snapshot, {}, saved);
            }
            std::ranges::copy(healthy, memory.begin());
        };
        auto middle = data().subspan(3 * unit);
        middle[RecordHeader::Layout::offset<&RecordHeader::prev_inv>()] ^= std::byte{1};
        verify(RingError::corrupted_link);
        ASSERT_TRUE(update_next(middle, 2 * unit));
        verify(RingError::corrupted_link);
        for (auto step : Counters{0, 1, header - 1, 2 * unit, 4 * unit, capacity, invalid_offset}) {
            ASSERT_TRUE(update_prev(middle, step));
            verify(RingError::corrupted_link);
        }
        ASSERT_TRUE(update_next(data().subspan(5 * unit), unit));
        verify(RingError::corrupted_link);
        ASSERT_TRUE(update_prev(data(), unit));
        auto full = reader().snapshot_after({}, output);
        ASSERT_TRUE(full);
        EXPECT_EQ(full.snapshot.validate(), RingError::corrupted_link);
        std::ranges::copy(healthy, memory.begin());

        for (auto counter : Counters{0, 1, 5, 6, 7}) {
            ASSERT_TRUE(write_record(middle, counter, unit, unit, {.message = "x"}));
            verify(RingError::corrupted_record);
        }
        write_at(middle, RecordHeader::Layout::offset<&RecordHeader::message_size>(), message_size_t{2});
        verify(RingError::corrupted_record);
        middle[0] ^= std::byte{1};
        verify(RingError::corrupted_record);
    }


    TEST_F(SnapshotTest, CorruptionInFullCopyNeverRequestsMoreCoverage)
    {
        append(8);
        auto full = reader().snapshot_after({}, output);
        ASSERT_TRUE(full);
        ASSERT_EQ(full.snapshot.validate(), RingError::none);
        ASSERT_EQ(full.snapshot.size(), 6u);
        ASSERT_TRUE(update_prev(MutableBlob{output}.subspan(4 * unit + padding), capacity));
        EXPECT_EQ(full.snapshot.validate(), RingError::corrupted_link);
        check(full.snapshot, {}, {});
    }


    TEST_F(SnapshotTest, InvalidTailAndStateDoNotTouchDestination)
    {
        append(3);
        const auto before = output;
        data()[2 * unit] ^= std::byte{1};
        EXPECT_EQ(reader().snapshot_after({}, output).error, RingError::corrupted_record);
        // The watermark proves exhaustion without even parsing the tail.
        EXPECT_TRUE(reader().snapshot_after({3}, {}));
        data()[2 * unit] ^= std::byte{1};

        region()[0] ^= std::byte{1};
        EXPECT_EQ(reader().snapshot_after({}, output).error, RingError::recovery_required);
        fixture::erase_states(region());
        EXPECT_EQ(reader().snapshot_after({}, output).error, RingError::invalid_state);
        EXPECT_EQ(output, before);
    }


    TEST_F(SnapshotTest, SeededVariableRecordsAndIndependentStaleHints)
    {
        std::mt19937 random{0x51A9C001};
        std::array<ReadCursor, 5> consumers{};
        for (int i = 0; i < 2000; ++i) {
            SCOPED_TRACE(i);
            const std::string message(random() % 96, static_cast<char>('a' + i % 26));
            ASSERT_TRUE(rings.write(0, {.message = message}));
            if (random() % 3 == 0)
                ASSERT_TRUE(rings.write(1, {}));

            auto& saved = consumers[random() % consumers.size()];
            auto hint = saved;
            if (random() % 3 == 0)
                hint.offset = random() % capacity;
            const auto live = reader();
            const auto expected = collect(live.after(saved.counter));
            auto result = live.snapshot_after(hint, output);
            ASSERT_TRUE(result);
            auto status = result.snapshot.validate();
            if (status == RingError::full_snapshot_required) {
                ASSERT_FALSE(result.snapshot.full());
                EXPECT_EQ(result.snapshot.cursor(), hint);
                result = live.snapshot_after({saved.counter, invalid_offset}, output);
                ASSERT_TRUE(result);
                ASSERT_TRUE(result.snapshot.full());
                status = result.snapshot.validate();
            }
            ASSERT_EQ(status, RingError::none);
            check(result.snapshot, expected, live.rbegin().cursor());
            saved = result.snapshot.cursor();
        }
    }

} // namespace logweaver::impl
