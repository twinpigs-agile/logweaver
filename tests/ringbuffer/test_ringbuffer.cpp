// File: tests/ringbuffer/test_ringbuffer.cpp
// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include "storage_fixture.hpp"

#include "../../src/ringbuffer/ringbuffer.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <random>
#include <string>
#include <vector>


namespace logweaver::impl {

    namespace {

        constexpr auto header_size =
            RingHeader::serialized_size;

        constexpr auto record_size =
            RecordHeader::serialized_size;


        class RingBufferTest : public ::testing::Test {

        protected:

            std::array<std::byte, 4096> memory{};

            RingBuffer ring{memory};


            void SetUp() override
            {
                ASSERT_EQ(ring.initialize(), RingError::none);
            }


            [[nodiscard]]
            WriteResult write(
                std::string_view message,
                timestamp_t time = 0
            )
            {
                return ring.write(
                    LogEntry{
                        .time_base = time,
                        .monotonic_ns = time,
                        .message = message
                    }
                );
            }
        };

    } // namespace


    TEST_F(RingBufferTest, Empty)
    {
        const auto state = ring.state();

        ASSERT_TRUE(state);

        EXPECT_TRUE(state->empty());
        EXPECT_FALSE(state->pending());

        EXPECT_EQ(state->counter, 0u);

        EXPECT_FALSE(ring.first());
        EXPECT_FALSE(ring.last());

        EXPECT_EQ(ring.validate(), RingError::none);
    }


    TEST_F(RingBufferTest, SingleRecord)
    {
        ASSERT_TRUE(write("A"));

        const auto record = ring.first();

        ASSERT_TRUE(record);

        EXPECT_EQ(record->record.prev(), 0u);
        EXPECT_EQ(record->record.next(), 0u);

        const auto next = ring.next(*record);
        const auto prev = ring.prev(*record);

        ASSERT_TRUE(next);
        ASSERT_TRUE(prev);

        EXPECT_EQ(next->offset, record->offset);
        EXPECT_EQ(prev->offset, record->offset);

        EXPECT_EQ(ring.validate(), RingError::none);
    }


    TEST(RingMetadataTest, WrapEvictionAndRecovery)
    {
        std::array<std::byte, header_size + 3 * (record_size + 6)> memory{};
        RingBuffer ring{memory};
        ASSERT_EQ(ring.initialize(), RingError::none);

        const auto make_entry = [](counter_t counter) {
            return LogEntry{
                .time_base = 100 - counter / 2,
                .monotonic_ns = 200 - counter,
                .pid = 300 + counter,
                .tid = 400 + counter,
                .hostname = counter % 2 ? "pc1" : "pc2",
                .process = counter % 2 ? "app" : "svc",
                .utc_offset_minutes = static_cast<std::int16_t>(counter % 2 ? 345 : -300)
            };
        };

        for (counter_t counter = 1; counter <= 5; ++counter) {
            const auto result = ring.write(make_entry(counter));
            ASSERT_TRUE(result);
            EXPECT_EQ(result.evicted, counter > 3 ? 1u : 0u);
        }

        const auto verify = [&] {
            ASSERT_EQ(ring.validate(), RingError::none);

            for (bool reverse : {false, true}) {
                auto position = reverse ? ring.last() : ring.first();

                for (counter_t index = 0; index < 3; ++index) {
                    ASSERT_TRUE(position);
                    const auto counter = reverse ? 5 - index : 3 + index;
                    const auto expected = make_entry(counter);
                    const auto& entry = position->record;

                    EXPECT_EQ(position->record.counter(), counter);
                    EXPECT_EQ(entry.time_base(), expected.time_base);
                    EXPECT_EQ(entry.monotonic_ns(), expected.monotonic_ns);
                    EXPECT_EQ(entry.utc_offset_minutes(), expected.utc_offset_minutes);
                    EXPECT_EQ(entry.pid(), expected.pid);
                    EXPECT_EQ(entry.tid(), expected.tid);
                    EXPECT_EQ(entry.hostname(), expected.hostname);
                    EXPECT_EQ(entry.process(), expected.process);

                    position = reverse ? ring.prev(*position) : ring.next(*position);
                }
            }
        };

        verify();

        fixture::erase_states(memory, std::byte{0xFF});
        const auto result = ring.repair();
        ASSERT_TRUE(result);
        EXPECT_TRUE(result.state_lost);
        EXPECT_EQ(result.recovered, 3u);

        verify();
    }


    TEST_F(RingBufferTest, ForwardTraversal)
    {
        ASSERT_TRUE(write("A"));
        ASSERT_TRUE(write("B"));
        ASSERT_TRUE(write("C"));

        auto position = ring.first();

        ASSERT_TRUE(position);

        const auto first = position->offset;

        for (const auto* expected : {"A", "B", "C"}) {
            ASSERT_TRUE(position);

            EXPECT_EQ(position->record.message(), expected);

            position = ring.next(*position);
        }

        ASSERT_TRUE(position);

        EXPECT_EQ(position->offset, first);

        EXPECT_EQ(ring.validate(), RingError::none);
    }


    TEST_F(RingBufferTest, ReverseTraversal)
    {
        ASSERT_TRUE(write("A"));
        ASSERT_TRUE(write("B"));
        ASSERT_TRUE(write("C"));

        auto position = ring.last();

        ASSERT_TRUE(position);

        const auto last = position->offset;

        for (const auto* expected : {"C", "B", "A"}) {
            ASSERT_TRUE(position);

            EXPECT_EQ(position->record.message(), expected);

            position = ring.prev(*position);
        }

        ASSERT_TRUE(position);

        EXPECT_EQ(position->offset, last);
    }


    TEST_F(RingBufferTest, FromEnd)
    {
        ASSERT_TRUE(write("A"));
        ASSERT_TRUE(write("B"));
        ASSERT_TRUE(write("C"));

        const auto a = ring.from_end(2);
        const auto b = ring.from_end(1);
        const auto c = ring.from_end(0);

        ASSERT_TRUE(a);
        ASSERT_TRUE(b);
        ASSERT_TRUE(c);

        EXPECT_EQ(a->record.message(), "A");
        EXPECT_EQ(b->record.message(), "B");
        EXPECT_EQ(c->record.message(), "C");

        EXPECT_FALSE(ring.from_end(3));
    }


    TEST_F(RingBufferTest, FindAfterIgnoresRepeatedAndDecreasingTimestamps)
    {
        ASSERT_TRUE(write("A", 300));
        ASSERT_TRUE(write("B", 100));
        ASSERT_TRUE(write("C", 100));

        const auto record = ring.find_after(1);

        ASSERT_TRUE(record);

        EXPECT_EQ(record->record.message(), "B");

        const auto last = ring.find_after(2);
        ASSERT_TRUE(last);
        EXPECT_EQ(last->record.message(), "C");
        EXPECT_FALSE(ring.find_after(3));
        EXPECT_EQ(ring.validate(), RingError::none);
    }


    TEST_F(RingBufferTest, Reopen)
    {
        ASSERT_TRUE(write("A"));

        RingBuffer another{memory};

        ASSERT_TRUE(another.write(
            LogEntry{.message = "B"}
        ));

        const auto last = ring.last();

        ASSERT_TRUE(last);

        EXPECT_EQ(last->record.message(), "B");
        EXPECT_EQ(last->record.counter(), 2u);
    }


    TEST_F(RingBufferTest, Relocate)
    {
        ASSERT_TRUE(write("A"));
        ASSERT_TRUE(write("B"));

        auto copy = memory;

        RingBuffer relocated{copy};

        EXPECT_EQ(relocated.validate(), RingError::none);

        const auto last = relocated.last();

        ASSERT_TRUE(last);

        EXPECT_EQ(last->record.message(), "B");
    }


    TEST_F(RingBufferTest, TooLarge)
    {
        const auto original = memory;

        const std::string text(memory.size(), 'A');

        const auto result = write(text);

        EXPECT_EQ(result.error, RingError::record_too_large);

        EXPECT_EQ(memory, original);
    }


    TEST(RingBufferBoundaryTest, TooSmall)
    {
        std::array<
            std::byte,
            RingBuffer::minimum_size - 1
        > memory{};

        RingBuffer ring{memory};

        EXPECT_EQ(
            ring.initialize(),
            RingError::buffer_too_small
        );

        EXPECT_EQ(
            ring.repair().error,
            RingError::buffer_too_small
        );
    }


    TEST(RingBufferBoundaryTest, MinimumSize)
    {
        std::array<
            std::byte,
            RingBuffer::minimum_size
        > memory{};

        RingBuffer ring{memory};

        ASSERT_EQ(ring.initialize(), RingError::none);

        for (counter_t i = 1; i <= 100; ++i) {
            const auto result = ring.write({});

            ASSERT_TRUE(result);

            EXPECT_EQ(result.counter, i);
            EXPECT_EQ(result.offset, 0u);
            EXPECT_EQ(result.evicted, i == 1 ? 0u : 1u);

            ASSERT_EQ(ring.validate(), RingError::none);
        }
    }


    TEST(RingBufferBoundaryTest, ExactFill)
    {
        std::array<
            std::byte,
            header_size + 3 * record_size
        > memory{};

        RingBuffer ring{memory};

        ASSERT_EQ(ring.initialize(), RingError::none);

        ASSERT_TRUE(ring.write({}));
        ASSERT_TRUE(ring.write({}));
        ASSERT_TRUE(ring.write({}));

        const auto fourth = ring.write({});

        ASSERT_TRUE(fourth);

        EXPECT_EQ(fourth.evicted, 1u);
        EXPECT_EQ(fourth.offset, 0u);

        EXPECT_EQ(ring.validate(), RingError::none);
    }


    TEST(RingBufferBoundaryTest, CountExceedsDataCapacityWithoutBackup)
    {
        std::array<std::byte, header_size + 2 * record_size> memory{};
        RingBuffer ring{memory};
        ASSERT_EQ(ring.initialize(), RingError::none);
        ASSERT_TRUE(ring.write({}));
        ASSERT_TRUE(ring.write({}));
        ASSERT_EQ(ring.validate(), RingError::none);
        const auto original = memory;

        auto committed = MutableBlob{memory}.first(RingState::serialized_size);
        std::ranges::fill(MutableBlob{memory}.last(RingState::serialized_size), std::byte{});
        // Keep the watermark high enough that only the count exceeds capacity.
        write_at(committed, RingState::Layout::offset<&RingState::counter>(), counter_t{3});
        write_at(committed, RingState::Layout::offset<&RingState::count>(), std::uint64_t{3});
        fixture::checksum<RingState>(committed);
        const auto before = memory;
        EXPECT_EQ(ring.validate(), RingError::invalid_state);
        EXPECT_EQ(memory, before);
        EXPECT_EQ(ring.write({}).error, RingError::invalid_state);
        EXPECT_EQ(memory, before);

        const auto result = ring.repair();
        ASSERT_EQ(result.error, RingError::none);
        EXPECT_TRUE(result.state_lost);
        EXPECT_EQ(result.recovered, 2u);
        ASSERT_EQ(ring.validate(), RingError::none);
        const auto first = ring.first();
        const auto last = ring.last();
        ASSERT_TRUE(first);
        ASSERT_TRUE(last);
        EXPECT_EQ(first->offset, 0u);
        EXPECT_EQ(first->record.counter(), 1u);
        EXPECT_EQ(last->offset, record_size);
        EXPECT_EQ(last->record.counter(), 2u);
        EXPECT_TRUE(std::ranges::equal(fixture::records(memory),
                                       Blob{original}.subspan(RingState::serialized_size, ring.capacity())));
    }


    TEST(RingBufferBoundaryTest, PendingWriteWithIncompleteFinalPayload)
    {
        constexpr auto frame = record_size + 2;
        std::array<std::byte, header_size + 2 * frame + 2> memory{};
        memory.front() = memory.back() = std::byte{0x5A};
        auto region = MutableBlob{memory}.subspan(1, header_size + 2 * frame);
        RingBuffer ring{region};
        ASSERT_EQ(ring.initialize(), RingError::none);
        ASSERT_TRUE(ring.write({.message = "AA"}));
        const auto original = memory;
        ASSERT_TRUE(ring.write({.message = "BB"}));

        // Keep the second reservation and header. The earlier committed
        // state, links and final payload byte still have their old values.
        std::copy_n(original.begin() + 1, RingState::serialized_size + frame, region.begin());
        fixture::records(region).back() = std::byte{};
        const auto interrupted = memory;
        EXPECT_EQ(ring.validate(), RingError::recovery_required);
        EXPECT_EQ(ring.write({.message = "CC"}).error, RingError::recovery_required);
        EXPECT_EQ(memory, interrupted);

        const auto result = ring.repair();
        ASSERT_TRUE(result);
        EXPECT_EQ(result.recovered, 1u);
        ASSERT_EQ(ring.validate(), RingError::none);
        const auto survivor = ring.first();
        ASSERT_TRUE(survivor);
        EXPECT_EQ(survivor->record.message(), "AA");
        const auto next = ring.write({.message = "CC"});
        ASSERT_TRUE(next);
        EXPECT_EQ(next.counter, 3u);
        EXPECT_EQ(next.evicted, 0u);
        EXPECT_EQ(ring.validate(), RingError::none);
        EXPECT_EQ(memory.front(), std::byte{0x5A});
        EXPECT_EQ(memory.back(), std::byte{0x5A});
    }


    TEST(RingBufferBoundaryTest, RepeatedWrap)
    {
        std::array<
            std::byte,
            header_size + 5 * record_size
        > memory{};

        RingBuffer ring{memory};

        ASSERT_EQ(ring.initialize(), RingError::none);

        for (counter_t i = 1; i <= 1000; ++i) {
            SCOPED_TRACE(i);

            const auto result = ring.write({});

            ASSERT_TRUE(result);

            ASSERT_EQ(ring.validate(), RingError::none);

            const auto state = ring.state();

            ASSERT_TRUE(state);

            EXPECT_EQ(
                state->count,
                std::min<counter_t>(i, 5)
            );

            const auto first = ring.first();

            ASSERT_TRUE(first);

            EXPECT_EQ(
                first->record.counter(),
                i > 5 ? i - 4 : 1
            );
        }
    }


    TEST_F(RingBufferTest, DamagedPayload)
    {
        ASSERT_TRUE(write("A"));

        const auto b = write("B");

        ASSERT_TRUE(b);
        ASSERT_TRUE(write("C"));

        memory[
            RingState::serialized_size + b.offset + record_size
        ] ^= std::byte{1};

        EXPECT_EQ(
            ring.validate(),
            RingError::corrupted_record
        );

        const auto result = ring.repair();

        ASSERT_TRUE(result);

        EXPECT_EQ(result.recovered, 2u);
        EXPECT_EQ(result.discarded, 1u);

        ASSERT_EQ(ring.validate(), RingError::none);

        const auto first = ring.first();
        const auto last = ring.last();

        ASSERT_TRUE(first);
        ASSERT_TRUE(last);

        EXPECT_EQ(first->record.message(), "A");
        EXPECT_EQ(last->record.message(), "C");

        const auto gap = last->offset - first->offset;
        EXPECT_EQ(first->record.next(), gap);
        EXPECT_EQ(last->record.prev(), gap);
        EXPECT_EQ(last->record.next(), ring.capacity() - gap);
        EXPECT_EQ(first->record.prev(), ring.capacity() - gap);
    }


    TEST_F(RingBufferTest, DamagedBothLinks)
    {
        ASSERT_TRUE(write("A"));

        const auto b = write("B");

        ASSERT_TRUE(b);
        ASSERT_TRUE(write("C"));

        using H = RecordHeader;

        const auto base = RingState::serialized_size + b.offset;

        memory[
            base + H::Layout::offset<&H::prev>()
        ] ^= std::byte{1};

        memory[
            base + H::Layout::offset<&H::next>()
        ] ^= std::byte{1};

        EXPECT_EQ(
            ring.validate(),
            RingError::corrupted_link
        );

        const auto result = ring.repair();

        ASSERT_TRUE(result);

        EXPECT_EQ(result.recovered, 3u);

        EXPECT_EQ(ring.validate(), RingError::none);
    }


    TEST_F(RingBufferTest, WriteAfterHole)
    {
        ASSERT_TRUE(write("A"));

        const auto b = write("B");
        const auto c = write("C");

        ASSERT_TRUE(b);
        ASSERT_TRUE(c);

        memory[
            RingState::serialized_size + b.offset + record_size
        ] ^= std::byte{1};

        ASSERT_TRUE(ring.repair());

        const auto d = write("D");

        ASSERT_TRUE(d);

        EXPECT_EQ(d.counter, 4u);

        EXPECT_EQ(
            d.offset,
            c.offset + record_size + 1
        );

        EXPECT_NE(d.offset, b.offset);

        EXPECT_EQ(ring.validate(), RingError::none);
    }


    TEST_F(RingBufferTest, DestroyBothStates)
    {
        ASSERT_TRUE(write("A"));
        ASSERT_TRUE(write("B"));
        ASSERT_TRUE(write("C"));

        fixture::erase_states(memory, std::byte{0xFF});

        EXPECT_FALSE(ring.state());

        const auto result = ring.repair();

        ASSERT_TRUE(result);

        EXPECT_TRUE(result.state_lost);
        EXPECT_EQ(result.recovered, 3u);

        ASSERT_EQ(ring.validate(), RingError::none);

        const auto d = write("D");

        ASSERT_TRUE(d);

        EXPECT_EQ(d.counter, 4u);
    }


    TEST_F(RingBufferTest, DestroyNewestState)
    {
        ASSERT_TRUE(write("A"));
        ASSERT_TRUE(write("B"));

        const auto state = ring.state();

        ASSERT_TRUE(state);

        const auto index = state->generation % 2;

        memory[
            RingHeader::offset(memory.size(), index)
        ] ^= std::byte{1};

        const auto remaining = ring.state();

        ASSERT_TRUE(remaining);

        EXPECT_TRUE(remaining->pending());

        ASSERT_TRUE(ring.repair());

        ASSERT_EQ(ring.validate(), RingError::none);

        const auto restored = ring.state();

        ASSERT_TRUE(restored);

        EXPECT_EQ(restored->count, 2u);
    }


    TEST_F(RingBufferTest, TailWithOneByteTooLittleForHeader)
    {
        ASSERT_TRUE(write("A"));
        ASSERT_TRUE(write("B"));

        auto committed = MutableBlob{memory}.first(RingState::serialized_size);
        const offset_t last = fixture::records(memory).size() - record_size + 1;
        write_at(committed, RingState::Layout::offset<&RingState::last>(), last);
        fixture::checksum<RingState>(committed);

        // Only the pending state remains usable.
        const auto before = memory;
        EXPECT_EQ(ring.validate(), RingError::recovery_required);
        EXPECT_EQ(write("C").error, RingError::recovery_required);
        EXPECT_EQ(memory, before);
        const auto result = ring.repair();
        ASSERT_TRUE(result);
        EXPECT_EQ(result.recovered, 2u);
        ASSERT_EQ(ring.validate(), RingError::none);
        const auto next = write("C");
        ASSERT_TRUE(next);
        EXPECT_EQ(next.counter, 3u);
    }


    TEST_F(RingBufferTest, DestroyNewestRecord)
    {
        ASSERT_TRUE(write("A"));
        ASSERT_TRUE(write("B"));

        const auto c = write("C");

        ASSERT_TRUE(c);

        memory[
            RingState::serialized_size + c.offset
        ] ^= std::byte{1};

        const auto result = ring.repair();

        ASSERT_TRUE(result);

        EXPECT_EQ(result.recovered, 2u);

        const auto d = write("D");

        ASSERT_TRUE(d);

        EXPECT_EQ(d.counter, 4u);
    }


    TEST_F(RingBufferTest, RepairEmptyGarbage)
    {
        memory.fill(std::byte{0xAB});

        const auto result = ring.repair();

        ASSERT_TRUE(result);

        EXPECT_EQ(result.recovered, 0u);

        EXPECT_EQ(ring.validate(), RingError::none);

        ASSERT_TRUE(write("A"));
    }


    TEST_F(RingBufferTest, RepairIsIdempotent)
    {
        ASSERT_TRUE(write("A"));

        const auto b = write("B");

        ASSERT_TRUE(b);
        ASSERT_TRUE(write("C"));

        memory[
            RingState::serialized_size + b.offset + record_size
        ] ^= std::byte{1};

        ASSERT_TRUE(ring.repair());

        const auto original = memory;

        ASSERT_TRUE(ring.repair());

        EXPECT_EQ(memory, original);
    }


    TEST_F(RingBufferTest, InitializeDoesNotResurrectRecords)
    {
        ASSERT_TRUE(write("A"));
        ASSERT_TRUE(write("B"));
        ASSERT_TRUE(write("C"));

        ASSERT_EQ(ring.initialize(), RingError::none);

        fixture::erase_states(memory, std::byte{});

        const auto result = ring.repair();

        ASSERT_TRUE(result);

        EXPECT_EQ(result.recovered, 0u);
    }


    TEST_F(RingBufferTest, ValidRecordInsideBlob)
    {
        std::array<std::byte, 256> nested{};

        ASSERT_TRUE(write_record(
            nested,
            1000000,
            0,
            0,
            LogEntry{.message = "Nested"}
        ));

        ASSERT_TRUE(ring.write(
            LogEntry{
                .message = "Outer",
                .blob = nested
            }
        ));

        ASSERT_TRUE(write("Second"));

        fixture::erase_states(memory, std::byte{});

        const auto result = ring.repair();

        ASSERT_TRUE(result);

        EXPECT_EQ(result.recovered, 2u);

        const auto state = ring.state();

        ASSERT_TRUE(state);

        EXPECT_EQ(state->counter, 2u);

        EXPECT_EQ(ring.validate(), RingError::none);
    }


    TEST_F(RingBufferTest, MultipleHoles)
    {
        std::array<offset_t, 10> offsets{};

        for (std::size_t i = 0; i < offsets.size(); ++i) {
            const auto result = write("Data");

            ASSERT_TRUE(result);

            offsets[i] = result.offset;
        }

        for (auto i : {1u, 3u, 6u, 8u})
            memory[
                RingState::serialized_size + offsets[i] + record_size
            ] ^= std::byte{1};

        const auto result = ring.repair();

        ASSERT_TRUE(result);

        EXPECT_EQ(result.recovered, 6u);

        ASSERT_EQ(ring.validate(), RingError::none);

        auto position = ring.first();

        for (auto counter : {1u, 3u, 5u, 6u, 8u, 10u}) {
            ASSERT_TRUE(position);

            EXPECT_EQ(
                position->record.counter(),
                counter
            );

            position = ring.next(*position);
        }
    }


    TEST_F(RingBufferTest, EverySingleByteCorruption)
    {
        std::mt19937 random{123456};

        std::uniform_int_distribution<std::size_t> length(0, 100);

        for (std::size_t i = 0; i < 1000; ++i) {
            const std::string text(
                length(random),
                static_cast<char>('A' + random() % 26)
            );

            ASSERT_TRUE(write(text));
        }

        ASSERT_EQ(ring.validate(), RingError::none);

        const auto state = ring.state();

        ASSERT_TRUE(state);

        const auto original = memory;

        for (std::size_t i = 0; i < memory.size(); ++i) {
            SCOPED_TRACE(i);

            memory = original;

            memory[i] ^= std::byte{0xFF};

            const auto result = ring.repair();

            ASSERT_TRUE(result);

            ASSERT_EQ(ring.validate(), RingError::none);

            const auto restored = ring.state();

            ASSERT_TRUE(restored);

            EXPECT_LE(restored->count, state->count);

            EXPECT_GE(
                restored->count + 1,
                state->count
            );

            EXPECT_GE(
                restored->counter,
                state->counter
            );
        }
    }


    TEST_F(RingBufferTest, RandomizedQueue)
    {
        std::mt19937 random{0x12345678};

        std::uniform_int_distribution<std::size_t> length(0, 400);

        std::deque<std::string> expected;

        for (counter_t i = 1; i <= 10000; ++i) {
            SCOPED_TRACE(i);

            const std::string message(
                length(random),
                static_cast<char>('A' + random() % 26)
            );

            const auto result = write(message, i);

            ASSERT_TRUE(result);

            ASSERT_LE(result.evicted, expected.size());

            for (std::uint64_t j = 0; j < result.evicted; ++j)
                expected.pop_front();

            expected.push_back(message);

            ASSERT_EQ(ring.validate(), RingError::none);

            const auto state = ring.state();

            ASSERT_TRUE(state);

            ASSERT_EQ(state->count, expected.size());

            auto forward = ring.first();

            ASSERT_TRUE(forward);

            const auto first_offset = forward->offset;
            offset_t circuit{};

            for (const auto& value : expected) {
                ASSERT_TRUE(forward);

                EXPECT_EQ(
                    forward->record.message(),
                    value
                );

                const auto successor = ring.next(*forward);
                ASSERT_TRUE(successor);
                const auto step = successor->offset >= forward->offset
                    ? successor->offset - forward->offset
                    : ring.capacity() - forward->offset + successor->offset;
                EXPECT_EQ(forward->record.next(), step);
                EXPECT_EQ(successor->record.prev(), step);
                circuit += step;
                forward = successor;
            }

            ASSERT_TRUE(forward);

            EXPECT_EQ(circuit, expected.size() == 1 ? 0u : ring.capacity());
            EXPECT_EQ(forward->offset, first_offset);

            auto backward = ring.last();

            ASSERT_TRUE(backward);

            const auto last_offset = backward->offset;

            for (auto it = expected.rbegin();
                 it != expected.rend();
                 ++it) {

                ASSERT_TRUE(backward);

                EXPECT_EQ(
                    backward->record.message(),
                    *it
                );

                backward = ring.prev(*backward);
            }

            ASSERT_TRUE(backward);

            EXPECT_EQ(backward->offset, last_offset);
        }
    }


    TEST(RingBufferRecoveryTest, RandomMemory)
    {
        std::mt19937 random{0xABCDEF};

        std::array<std::byte, 1026> memory{};

        RingBuffer ring{
            MutableBlob{memory}.subspan(1, 1024)
        };

        for (std::size_t i = 0; i < 1000; ++i) {
            SCOPED_TRACE(i);

            for (auto& byte : memory)
                byte = static_cast<std::byte>(random() & 0xFFu);

            memory.front() = std::byte{0xAB};
            memory.back() = std::byte{0xCD};

            ASSERT_TRUE(ring.repair());

            ASSERT_EQ(ring.validate(), RingError::none);

            EXPECT_EQ(memory.front(), std::byte{0xAB});
            EXPECT_EQ(memory.back(), std::byte{0xCD});

            ASSERT_TRUE(ring.write({}));

            ASSERT_EQ(ring.validate(), RingError::none);
        }
    }


} // namespace logweaver::impl
