// File: tests/ringbuffer/test_recordbatch.cpp
// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include "storage_fixture.hpp"

#include "../../src/ringbuffer/ringbuffers.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <random>
#include <string>
#include <vector>


namespace logweaver::impl {

    namespace {

        using Memory = std::vector<std::byte>;
        using Counters = std::vector<counter_t>;
        constexpr auto header = RingHeader::serialized_size;
        constexpr auto length = RecordHeader::serialized_size;
        constexpr auto maximum = std::numeric_limits<counter_t>::max();
        constexpr auto guard = std::byte{0xA5};

        static_assert(std::ranges::borrowed_range<RecordBatch>);
        static_assert(std::ranges::forward_range<RecordBatch>);
        static_assert(std::same_as<std::ranges::range_reference_t<RecordBatch>, Record>);
        static_assert(sizeof(RecordBatch) == sizeof(Blob));


        Counters counters(RecordBatch batch)
        {
            Counters result;
            for (auto record : batch)
                result.push_back(record.counter());
            return result;
        }


        class BatchTest : public ::testing::Test {

        protected:

            static constexpr std::array<std::uint64_t, 2> sizes{
                RingBuffer::minimum_size, header + 6 * length
            };

            Memory memory = Memory(*RingBuffers::required_size(sizes));
            RingBuffers rings{memory};
            Memory output = Memory(6 * length + 2, guard);

            void SetUp() override
            {
                ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
            }

            Blob batch_bytes(const CopyResult& result) const
            {
                return Blob{output}.first(result.bytes);
            }
        };

    } // namespace


    TEST_F(BatchTest, EmptyAndCaughtUp)
    {
        const auto reader = *rings.buffer(1);
        const auto empty = reader.copy_after(0, {});
        ASSERT_TRUE(empty);
        EXPECT_EQ(empty.bytes, 0u);
        EXPECT_EQ(empty.records, 0u);
        EXPECT_EQ(empty.last_counter, 0u);
        EXPECT_FALSE(empty.more);
        EXPECT_TRUE(RecordBatch{}.empty());
        EXPECT_EQ(RecordBatch{}.validate(), RingError::none);

        ASSERT_TRUE(rings.write(1, {}));
        for (auto cursor : {counter_t{1}, maximum}) {
            const auto done = reader.copy_after(cursor, output);
            EXPECT_TRUE(done);
            EXPECT_FALSE(done.more);
            EXPECT_EQ(done.records, 0u);
            EXPECT_EQ(done.last_counter, 0u);
            EXPECT_EQ(done.bytes, 0u);
        }
        EXPECT_EQ(output, Memory(output.size(), guard));
    }


    TEST_F(BatchTest, CursorOffsetsAndIndependentConsumersAcrossWrites)
    {
        const auto reader = *rings.buffer(1);
        EXPECT_EQ(RingReader::iterator{}.offset(), invalid_offset);
        EXPECT_EQ(reader.begin().offset(), invalid_offset);
        EXPECT_EQ(reader.rend().offset(), invalid_offset);
        EXPECT_EQ(reader.unread_count(ReadCursor{}), 0u);
        EXPECT_EQ(reader.copy_after(ReadCursor{}, {}, 2).cursor, ReadCursor{});

        const auto first = rings.write(1, {.message = "one"});
        ASSERT_TRUE(first);
        ASSERT_TRUE(rings.write(0, {}));
        const auto second = rings.write(1, {.message = "three"});
        ASSERT_TRUE(second);
        const auto slow = reader.begin().cursor();
        const auto fast = reader.rbegin().cursor();
        EXPECT_EQ(slow, (ReadCursor{1, first.offset}));
        EXPECT_EQ(fast, (ReadCursor{3, second.offset}));
        EXPECT_EQ((++reader.begin()).offset(), reader.rbegin().offset());
        EXPECT_EQ((++reader.rbegin()).offset(), reader.begin().offset());
        EXPECT_EQ(reader.end().cursor(), ReadCursor{});
        EXPECT_EQ(reader.unread_count(fast), 0u);
        EXPECT_EQ(reader.copy_after(fast, output).cursor, fast);

        ASSERT_TRUE(rings.write(0, {}));
        ASSERT_TRUE(rings.write(1, {}));
        ASSERT_TRUE(rings.write(1, {}));
        EXPECT_EQ(reader.unread_count(slow), 3u);
        EXPECT_EQ(reader.unread_count(fast), 2u);
        EXPECT_EQ(reader.unread_count(4), 2u);
        const auto reverse = reader.after(fast) | std::views::reverse;
        EXPECT_TRUE(std::ranges::equal(reverse, Counters{6, 5}, {}, &Record::counter));
        const auto page = reader.copy_after(slow, output, 1);
        ASSERT_TRUE(page);
        EXPECT_EQ(page.cursor, fast);
        EXPECT_TRUE(page.more);
        EXPECT_EQ(counters(RecordBatch{batch_bytes(page)}), Counters{3});
        const auto rest = reader.copy_after(fast, output, 2);
        ASSERT_TRUE(rest);
        EXPECT_FALSE(rest.more);
        EXPECT_EQ(rest.cursor, reader.rbegin().cursor());
        EXPECT_EQ(counters(RecordBatch{batch_bytes(rest)}), (Counters{5, 6}));
        EXPECT_EQ(reader.unread_count(slow), 3u);
    }


    TEST_F(BatchTest, CursorSurvivesWrapThenFallsBackAfterEviction)
    {
        const auto reader = *rings.buffer(1);
        for (int i = 0; i < 5; ++i)
            ASSERT_TRUE(rings.write(1, {}));
        const auto saved = reader.rbegin().cursor();
        for (int i = 0; i < 3; ++i)
            ASSERT_TRUE(rings.write(1, {}));
        const auto before = memory;
        for (const auto offset : {saved.offset, invalid_offset, maximum - 1, offset_t{1},
                                  reader.begin().offset(), reader.rbegin().offset()}) {
            SCOPED_TRACE(offset);
            const ReadCursor cursor{saved.counter, offset};
            ASSERT_EQ(reader.unread_count(cursor), 3u);
            EXPECT_TRUE(std::ranges::equal(reader.after(cursor), Counters{6, 7, 8}, {}, &Record::counter));
            const auto first = reader.copy_after(cursor, output, 2);
            ASSERT_TRUE(first);
            EXPECT_EQ(first.cursor, (ReadCursor{7, 0}));
            EXPECT_TRUE(first.more);
            EXPECT_EQ(counters(RecordBatch{batch_bytes(first)}), (Counters{6, 7}));
            const auto second = reader.copy_after(first.cursor, output);
            EXPECT_EQ(second.cursor, reader.rbegin().cursor());
            EXPECT_FALSE(second.more);
        }
        EXPECT_EQ(memory, before);

        for (int i = 0; i < 4; ++i)
            ASSERT_TRUE(rings.write(1, {}));
        EXPECT_EQ(reader.unread_count(saved), 6u);
        EXPECT_TRUE(std::ranges::equal(reader.after(saved), reader, {}, &Record::counter, &Record::counter));
        const auto resumed = reader.copy_after(saved, output, 2);
        ASSERT_TRUE(resumed);
        EXPECT_EQ(counters(RecordBatch{batch_bytes(resumed)}), (Counters{7, 8}));
        EXPECT_EQ(resumed.cursor, (ReadCursor{8, length}));
    }


    TEST_F(BatchTest, RecordAndByteLimitsPreserveLastCompleteCursor)
    {
        const auto reader = *rings.buffer(1);
        ASSERT_TRUE(rings.write(1, {}));
        const auto saved = reader.begin().cursor();
        ASSERT_TRUE(rings.write(1, {.message = "abc"}));
        ASSERT_TRUE(rings.write(1, {.message = "longer"}));
        const auto second = reader.after(saved).begin().cursor();
        for (const auto cursor : {saved, ReadCursor{saved.counter}}) {
            const auto zero = reader.copy_after(cursor, {}, 0);
            EXPECT_TRUE(zero);
            EXPECT_TRUE(zero.more);
            EXPECT_EQ(zero.cursor, cursor);
            EXPECT_EQ(zero.bytes, 0u);
            EXPECT_EQ(zero.required_bytes, 0u);
            const auto small = reader.copy_after(cursor, MutableBlob{output}.first(length + 2), 1);
            EXPECT_EQ(small.error, RingError::buffer_too_small);
            EXPECT_EQ(small.required_bytes, length + 3);
            EXPECT_EQ(small.cursor, cursor);
            EXPECT_EQ(small.last_counter, 0u);
            EXPECT_TRUE(small.more);
            const auto retry = reader.copy_after(small.cursor, MutableBlob{output}.first(small.required_bytes), 2);
            ASSERT_TRUE(retry);
            EXPECT_EQ(retry.bytes, length + 3);
            EXPECT_EQ(retry.required_bytes, 0u);
            EXPECT_EQ(retry.cursor, second);
            EXPECT_TRUE(retry.more);
            const auto overlap = reader.copy_after(cursor, memory, 2);
            EXPECT_EQ(overlap.error, RingError::overlapping_source);
            EXPECT_EQ(overlap.cursor, cursor);
            const auto partial = reader.copy_after(cursor, MutableBlob{output}.first(2 * length + 8), 2);
            EXPECT_TRUE(partial);
            EXPECT_EQ(partial.bytes, length + 3);
            EXPECT_EQ(partial.required_bytes, 0u);
            EXPECT_EQ(partial.cursor, second);
            EXPECT_TRUE(partial.more);
            EXPECT_EQ(output[partial.bytes], guard);
            const auto all = reader.copy_after(cursor, output, 2);
            EXPECT_EQ(all.cursor, reader.rbegin().cursor());
            EXPECT_EQ(all.records, 2u);
            EXPECT_FALSE(all.more);
            EXPECT_FALSE(reader.copy_after(all.cursor, {}, 0).more);
            std::ranges::fill(output, guard);
        }
    }


    TEST_F(BatchTest, RecoveryRemovesConsecutiveRecordsIncludingCachedPosition)
    {
        const auto reader = *rings.buffer(1);
        for (int i = 0; i < 6; ++i)
            ASSERT_TRUE(rings.write(1, {}));
        const auto saved = std::ranges::next(reader.begin(), 2).cursor();
        const auto live = reader.begin().cursor();
        auto data = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 1));
        for (auto i : {1u, 2u, 3u})
            data[i * length + RecordHeader::Layout::offset<&RecordHeader::crc>()] ^= std::byte{1};
        ASSERT_TRUE(rings.repair());
        ASSERT_EQ(reader.validate(), RingError::none);
        for (const auto cursor : {saved, live}) {
            EXPECT_EQ(reader.unread_count(cursor), 2u);
            EXPECT_TRUE(std::ranges::equal(reader.after(cursor), Counters{5, 6}, {}, &Record::counter));
            const auto page = reader.copy_after(cursor, output, 1);
            ASSERT_TRUE(page);
            EXPECT_EQ(page.cursor, (ReadCursor{5, 4 * length}));
            EXPECT_TRUE(page.more);
            EXPECT_EQ(RecordBatch{batch_bytes(page)}.validate(), RingError::none);
        }
    }


    TEST_F(BatchTest, CorruptionAfterValidCursorReportsOnlyCopiedPrefix)
    {
        const auto reader = *rings.buffer(1);
        for (int i = 0; i < 6; ++i)
            ASSERT_TRUE(rings.write(1, {}));
        const auto cursor = (++reader.begin()).cursor();
        auto data = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 1));
        ASSERT_TRUE(update_prev(data.subspan(4 * length), invalid_offset));
        const auto before = memory;
        const auto page = reader.copy_after(cursor, output, 2);
        ASSERT_TRUE(page);
        EXPECT_TRUE(page.more);
        EXPECT_EQ(page.cursor, (ReadCursor{4, 3 * length}));
        const auto partial = reader.copy_after(cursor, output);
        EXPECT_EQ(partial.error, RingError::corrupted_link);
        EXPECT_EQ(partial.cursor, page.cursor);
        EXPECT_EQ(partial.records, 2u);
        EXPECT_EQ(counters(RecordBatch{batch_bytes(partial)}), (Counters{3, 4}));
        const auto failed = reader.copy_after(page.cursor, output);
        EXPECT_EQ(failed.error, RingError::corrupted_link);
        EXPECT_EQ(failed.cursor, page.cursor);
        EXPECT_FALSE(reader.unread_count(page.cursor));
        EXPECT_EQ(before, memory);
    }


    TEST_F(BatchTest, CopyAndValidateByCounterWhenTimestampsMoveBackwards)
    {
        ASSERT_TRUE(rings.write(1, {.time_base = maximum, .monotonic_ns = maximum}));
        ASSERT_TRUE(rings.write(1, {.time_base = 42, .monotonic_ns = 7}));
        ASSERT_TRUE(rings.write(0, {}));
        ASSERT_TRUE(rings.write(1, {.time_base = 0, .monotonic_ns = 7}));
        ASSERT_TRUE(rings.write(1, {.time_base = 0, .monotonic_ns = 1}));

        const auto result = rings.buffer(1)->copy_after(1, output);
        ASSERT_TRUE(result);
        EXPECT_EQ(result.last_counter, 5u);
        const RecordBatch batch{batch_bytes(result)};
        ASSERT_EQ(batch.validate(), RingError::none);
        EXPECT_EQ(counters(batch), (Counters{2, 4, 5}));
        EXPECT_TRUE(std::ranges::equal(batch, std::array{42u, 0u, 0u}, {}, &Record::time_base));
        EXPECT_TRUE(std::ranges::equal(batch, std::array{7u, 7u, 1u}, {}, &Record::monotonic_ns));
    }


    TEST_F(BatchTest, WholeRecordsOnlyAtEveryDestinationBoundary)
    {
        ASSERT_TRUE(rings.write(1, {.message = "one"}));
        ASSERT_TRUE(rings.write(0, {}));
        ASSERT_TRUE(rings.write(1, {.tag = "network", .blob = as_blob("data")}));
        ASSERT_TRUE(rings.write(1, {}));
        const auto reader = *rings.buffer(1);
        const auto original = memory;
        Memory expected;
        std::vector<std::size_t> ends{0};
        Counters numbers{0};
        for (auto record : reader) {
            const auto raw = record.raw();
            expected.insert(expected.end(), raw.begin(), raw.end());
            ends.push_back(expected.size());
            numbers.push_back(record.counter());
        }
        ASSERT_EQ(numbers, (Counters{0, 1, 3, 4}));

        for (std::size_t size = 0; size <= expected.size() + 1; ++size) {
            SCOPED_TRACE(size);
            std::ranges::fill(output, guard);
            auto destination = MutableBlob{output}.subspan(1, size);
            const auto result = reader.copy_after(0, destination);
            const auto count = std::ranges::upper_bound(ends, size) - ends.begin() - 1;
            EXPECT_EQ(result.error, count ? RingError::none : RingError::buffer_too_small);
            EXPECT_EQ(result.required_bytes, count ? 0u : ends[1]);
            EXPECT_EQ(result.records, count);
            ASSERT_EQ(result.bytes, ends[count]);
            EXPECT_EQ(result.last_counter, numbers[count]);
            EXPECT_EQ(result.more, size < expected.size());
            const auto bytes = destination.first(result.bytes);
            EXPECT_TRUE(std::ranges::equal(bytes, Blob{expected}.first(result.bytes)));
            EXPECT_EQ(RecordBatch{bytes}.validate(), RingError::none);
            EXPECT_EQ(output.front(), guard);
            EXPECT_TRUE(std::ranges::all_of(Blob{output}.subspan(1 + result.bytes),
                                            [](auto value) { return value == guard; }));
        }
        EXPECT_EQ(memory, original);
    }


    TEST_F(BatchTest, ResumeAcrossGapsWrapAndEviction)
    {
        const auto reader = *rings.buffer(1);
        for (int i = 0; i < 8; ++i) {
            ASSERT_TRUE(rings.write(1, {}));
            ASSERT_TRUE(rings.write(0, {}));
        }

        const auto page = MutableBlob{output}.first(2 * length);
        const auto first = reader.copy_after(1, page);
        ASSERT_TRUE(first);
        EXPECT_EQ(counters(RecordBatch{batch_bytes(first)}), (Counters{5, 7}));
        EXPECT_EQ(first.last_counter, 7u);
        EXPECT_TRUE(first.more);
        const auto second = reader.copy_after(first.last_counter, page);
        ASSERT_TRUE(second);
        EXPECT_EQ(counters(RecordBatch{batch_bytes(second)}), (Counters{9, 11}));
        EXPECT_TRUE(second.more);
        const auto last = reader.copy_after(second.last_counter, page);
        ASSERT_TRUE(last);
        EXPECT_EQ(counters(RecordBatch{batch_bytes(last)}), (Counters{13, 15}));
        EXPECT_FALSE(last.more);
        const auto gap = reader.copy_after(10, output);
        ASSERT_TRUE(gap);
        EXPECT_EQ(counters(RecordBatch{batch_bytes(gap)}), (Counters{11, 13, 15}));

        for (int i = 0; i < 7; ++i)
            ASSERT_TRUE(rings.write(1, {}));
        const auto resumed = reader.copy_after(last.last_counter, output);
        ASSERT_TRUE(resumed);
        EXPECT_EQ(counters(RecordBatch{batch_bytes(resumed)}), (Counters{18, 19, 20, 21, 22, 23}));
    }


    TEST_F(BatchTest, PackedBytesSurviveSourceReuseAndRetainPhysicalLinks)
    {
        ASSERT_TRUE(rings.write(1, {}));
        ASSERT_TRUE(rings.write(1, {.pid = 7, .tag = "net", .message = "abc", .blob = as_blob("xyz")}));
        ASSERT_TRUE(rings.write(1, {}));
        const auto reader = *rings.buffer(1);
        const auto original = memory;
        const auto result = reader.copy_after(1, output);
        ASSERT_TRUE(result);
        EXPECT_EQ(memory, original);
        ASSERT_EQ(result.records, 2u);
        ASSERT_EQ(result.bytes, 2 * length + 9);
        const RecordBatch batch{batch_bytes(result)};
        auto it = RecordBatch{batch_bytes(result)}.begin();
        auto copy = it;
        const auto saved = *it++;
        EXPECT_EQ((*it).counter(), 3u);
        EXPECT_EQ((*copy).counter(), 2u);
        EXPECT_EQ(saved.raw().data(), output.data());
        EXPECT_EQ(saved.prev(), length);
        EXPECT_EQ(saved.next(), length + 9);
        EXPECT_TRUE(std::ranges::equal(saved.raw(), reader.from_end(1)->record.raw()));
        EXPECT_TRUE(std::ranges::equal((*it).raw(), reader.last()->record.raw()));
        EXPECT_EQ(++it, batch.end());
        EXPECT_EQ(it.error(), RingError::none);
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
        EXPECT_EQ(batch.validate(), RingError::none);
        EXPECT_EQ(saved.message(), "abc");
        EXPECT_EQ(saved.tag(), "net");
        EXPECT_TRUE(std::ranges::equal(saved.blob(), as_blob("xyz")));
        EXPECT_EQ(std::ranges::distance(batch | std::views::filter([](Record r) {
            return r.pid() == 7;
        })), 1);
    }


    TEST_F(BatchTest, RejectsAliasingBeforeAnyWrite)
    {
        ASSERT_TRUE(rings.write(1, {}));
        auto region = fixture::ring(MutableBlob{memory}, sizes, 1);
        const auto reader = *rings.buffer(1);
        const auto original = memory;
        for (auto destination : {region.first(RingState::serialized_size), fixture::records(region),
                                 region.last(RingState::serialized_size),
                                 MutableBlob{memory}.first(fixture::start(sizes, 1) + 1)}) {
            const auto result = reader.copy_after(0, destination);
            EXPECT_EQ(result.error, RingError::overlapping_source);
            EXPECT_EQ(result.records, 0u);
            EXPECT_EQ(result.bytes, 0u);
        }
        EXPECT_EQ(memory, original);
    }


    TEST_F(BatchTest, PayloadCrcIsDeferredAndRecoveryLeavesHoles)
    {
        for (int i = 0; i < 5; ++i)
            ASSERT_TRUE(rings.write(1, {.message = "x"}));
        const auto reader = *rings.buffer(1);
        auto data = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 1));
        data[length + 1 + length] ^= std::byte{1};
        const auto before = memory;
        const auto result = reader.copy_after(0, output);
        ASSERT_TRUE(result);
        EXPECT_EQ(memory, before);
        const RecordBatch damaged{batch_bytes(result)};
        EXPECT_EQ(counters(damaged), (Counters{1, 2, 3, 4, 5}));
        EXPECT_EQ(std::ranges::count_if(damaged, check_payload), 4);
        EXPECT_EQ(damaged.validate(), RingError::corrupted_record);

        ASSERT_TRUE(rings.repair());
        const auto repaired = reader.copy_after(0, output);
        ASSERT_TRUE(repaired);
        EXPECT_EQ(repaired.bytes, 4 * (length + 1));
        const RecordBatch batch{batch_bytes(repaired)};
        EXPECT_EQ(counters(batch), (Counters{1, 3, 4, 5}));
        EXPECT_EQ(batch.validate(), RingError::none);
    }


    TEST_F(BatchTest, StructuralCorruptionReportsOnlyCompletePrefix)
    {
        for (int i = 0; i < 5; ++i)
            ASSERT_TRUE(rings.write(1, {}));
        const auto reader = *rings.buffer(1);
        auto data = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 1));
        ASSERT_TRUE(update_prev(data.subspan(2 * length), invalid_offset));
        const auto damaged = memory;
        const auto page = reader.copy_after(0, MutableBlob{output}.first(2 * length));
        ASSERT_TRUE(page);
        EXPECT_TRUE(page.more);
        EXPECT_EQ(page.last_counter, 2u);
        EXPECT_EQ(page.bytes, 2 * length);

        const auto result = reader.copy_after(0, output);
        EXPECT_EQ(result.error, RingError::corrupted_link);
        EXPECT_EQ(result.last_counter, 2u);
        EXPECT_EQ(result.records, 2u);
        ASSERT_EQ(result.bytes, 2 * length);
        EXPECT_EQ(counters(RecordBatch{batch_bytes(result)}), (Counters{1, 2}));
        EXPECT_EQ(output[result.bytes], guard);
        const auto suffix = reader.copy_after(4, output);
        ASSERT_TRUE(suffix);
        EXPECT_EQ(suffix.last_counter, 5u);
        const auto interrupted = reader.copy_after(1, output);
        EXPECT_EQ(interrupted.error, RingError::corrupted_link);
        EXPECT_EQ(interrupted.bytes, 0u);
        EXPECT_EQ(memory, damaged);
    }


    TEST_F(BatchTest, BatchUsesLengthsEvenWithBrokenPhysicalLinks)
    {
        ASSERT_TRUE(write_record(output, 1, maximum, maximum, {}));
        auto second = MutableBlob{output}.subspan(length);
        ASSERT_TRUE(write_record(second, 4, 1, 2, {.message = "two"}));
        output[RecordHeader::Layout::offset<&RecordHeader::next>()] ^= std::byte{1};
        const RecordBatch batch{Blob{output}.first(2 * length + 3)};
        EXPECT_EQ(counters(batch), (Counters{1, 4}));
        EXPECT_EQ(batch.validate(), RingError::none);
        EXPECT_FALSE(check_integrity(*batch.begin()));

        for (std::size_t extra = 1; extra < length + 3; ++extra) {
            const RecordBatch truncated{Blob{output}.first(length + extra)};
            auto it = truncated.begin();
            ASSERT_NE(it, truncated.end());
            EXPECT_EQ(++it, truncated.end());
            EXPECT_EQ(it.error(), RingError::corrupted_record);
            EXPECT_EQ(truncated.validate(), RingError::corrupted_record);
        }
        write_at(second, RecordHeader::Layout::offset<&RecordHeader::blob_size>(),
                 std::numeric_limits<blob_size_t>::max());
        EXPECT_EQ(counters(batch), Counters{1});
        EXPECT_EQ(batch.validate(), RingError::corrupted_record);
        output.front() ^= std::byte{1};
        EXPECT_TRUE(batch.empty());
        EXPECT_EQ(batch.begin().error(), RingError::corrupted_record);
    }


    TEST_F(BatchTest, InvalidStateAndCorruptRecordExtents)
    {
        ASSERT_TRUE(rings.write(1, {}));
        ASSERT_TRUE(rings.write(1, {}));
        const auto reader = *rings.buffer(1);
        auto region = fixture::ring(MutableBlob{memory}, sizes, 1);
        auto data = fixture::records(region);
        write_at(data, RecordHeader::Layout::offset<&RecordHeader::message_size>(),
                 std::numeric_limits<message_size_t>::max());
        EXPECT_EQ(reader.copy_after(0, output).error, RingError::corrupted_record);
        EXPECT_EQ(reader.copy_after(1, output).error, RingError::corrupted_record);
        region.front() ^= std::byte{1};
        EXPECT_EQ(reader.copy_after(0, output).error, RingError::recovery_required);
        region.last(RingState::serialized_size).front() ^= std::byte{1};
        EXPECT_EQ(reader.copy_after(1, output).error, RingError::invalid_state);
        EXPECT_EQ(output, Memory(output.size(), guard));
    }


    TEST_F(BatchTest, SingleRecordAndMaximumCounter)
    {
        fixture::counter(memory, maximum - 1);
        ASSERT_EQ(rings.write(0, {}).counter, maximum);
        const auto reader = *rings.buffer(0);
        EXPECT_EQ(reader.copy_after(maximum - 1, {}).error, RingError::buffer_too_small);
        const auto result = reader.copy_after(maximum - 1, MutableBlob{output}.first(length));
        ASSERT_TRUE(result);
        EXPECT_EQ(result.last_counter, maximum);
        EXPECT_EQ(result.bytes, length);
        EXPECT_EQ(result.records, 1u);
        EXPECT_FALSE(result.more);
        EXPECT_EQ(counters(RecordBatch{batch_bytes(result)}), Counters{maximum});
        EXPECT_EQ(reader.copy_after(maximum, output).records, 0u);
        EXPECT_EQ(result.cursor, (ReadCursor{maximum, 0}));
        EXPECT_EQ(reader.unread_count(result.cursor), 0u);
        EXPECT_TRUE(reader.after(result.cursor).empty());
        EXPECT_EQ(reader.copy_after(result.cursor, output, 1).cursor, result.cursor);
    }


    TEST_F(BatchTest, RandomizedIncrementalConsumersMatchSurvivingRecords)
    {
        constexpr std::uint32_t seed = 834973;
        std::mt19937 random{seed};
        const auto reader = *rings.buffer(1);
        std::array<ReadCursor, 3> consumers{};
        for (int i = 0; i < 3000; ++i) {
            SCOPED_TRACE(::testing::Message() << "seed=" << seed << ", step=" << i);
            if (random() % 4 == 0)
                ASSERT_TRUE(rings.write(0, {}));
            else {
                const std::string text(random() % 70, 'x');
                ASSERT_TRUE(rings.write(1, {.message = text}));
            }
            auto& cursor = consumers[random() % consumers.size()];
            auto request = cursor;
            if (random() % 5 == 0)
                request.offset = random() % reader.capacity();
            const auto limit = random() % 7;
            const auto bytes = random() % output.size();
            auto expected = request;
            Memory packed;
            Counters unread;
            std::size_t copied{};
            for (auto it = reader.begin(); it != reader.end(); ++it) {
                const auto record = *it;
                if (record.counter() <= request.counter)
                    continue;
                unread.push_back(record.counter());
                if (copied + 1 != unread.size() || copied == limit || record.size() > bytes - packed.size())
                    continue;
                const auto raw = record.raw();
                packed.insert(packed.end(), raw.begin(), raw.end());
                expected = it.cursor();
                ++copied;
            }

            ASSERT_EQ(reader.unread_count(request), unread.size());
            ASSERT_TRUE(std::ranges::equal(reader.after(request), unread, {}, &Record::counter));
            ASSERT_TRUE(std::ranges::equal(reader.after(request) | std::views::reverse,
                                           unread | std::views::reverse, {}, &Record::counter));
            const auto page = reader.copy_after(request, MutableBlob{output}.first(bytes), limit);
            EXPECT_EQ(page.error, limit && !copied && !unread.empty()
                                  ? RingError::buffer_too_small : RingError::none);
            EXPECT_EQ(page.cursor, expected);
            EXPECT_EQ(page.last_counter, copied ? expected.counter : 0);
            EXPECT_EQ(page.more, copied < unread.size());
            ASSERT_EQ(page.records, copied);
            ASSERT_EQ(page.bytes, packed.size());
            EXPECT_TRUE(std::ranges::equal(batch_bytes(page), packed));
            cursor = page.cursor;
        }
    }


    TEST_F(BatchTest, RandomizedCopiesMatchIndependentByteSequence)
    {
        constexpr std::uint32_t seed = 42987;
        std::mt19937 random{seed};
        SCOPED_TRACE(::testing::Message() << "seed=" << seed);
        const auto reader = *rings.buffer(1);
        for (counter_t number = 1; number <= 2000; ++number) {
            SCOPED_TRACE(::testing::Message() << "iteration=" << number);
            const auto fill = static_cast<char>(random());
            const auto size = random() % 113;
            const std::string message(size, fill);
            if (random() % 4 == 0)
                ASSERT_TRUE(rings.write(0, {}));
            else
                ASSERT_TRUE(rings.write(1, {.message = message}));

            const auto cursor = number - std::min<counter_t>(number, random() % 10);
            const auto capacity = random() % output.size();
            SCOPED_TRACE(::testing::Message() << "cursor=" << cursor << ", capacity=" << capacity);
            Memory expected;
            Counters sequence;
            bool more = false;
            for (const auto record : reader) {
                if (record.counter() <= cursor)
                    continue;
                if (record.size() > capacity - expected.size()) {
                    more = true;
                    break;
                }
                sequence.push_back(record.counter());
                const auto raw = record.raw();
                expected.insert(expected.end(), raw.begin(), raw.end());
            }

            const auto result = reader.copy_after(cursor, MutableBlob{output}.first(capacity));
            ASSERT_EQ(result.error, more && sequence.empty() ? RingError::buffer_too_small : RingError::none);
            ASSERT_EQ(result.bytes, expected.size());
            EXPECT_EQ(result.more, more);
            EXPECT_EQ(result.records, sequence.size());
            EXPECT_EQ(result.last_counter, sequence.empty() ? 0 : sequence.back());
            EXPECT_TRUE(std::ranges::equal(batch_bytes(result), expected));
            const RecordBatch batch{batch_bytes(result)};
            EXPECT_EQ(counters(batch), sequence);
            EXPECT_EQ(batch.validate(), RingError::none);
        }
    }

} // namespace logweaver::impl
