// File: tests/ringbuffer/test_crash.cpp
// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include "storage_fixture.hpp"

#include "../../src/ringbuffer/ringbuffer.hpp"
#include "write_trace.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>


#ifndef LOGWEAVER_FAULT_INJECTION
#error LOGWEAVER_FAULT_INJECTION must be enabled
#endif


namespace logweaver::impl {

    namespace {

        constexpr auto header_size =
            RingHeader::serialized_size;

        constexpr auto record_size =
            RecordHeader::serialized_size;


        using namespace fault;


        class WriteTrace {

        public:

            void start(MutableBlob memory)
            {
                memory_ = memory;

                writes_.clear();
                stores = 0;
            }


            [[nodiscard]]
            std::vector<ByteWrite> stop() noexcept
            {
                memory_ = {};

                return std::exchange(writes_, {});
            }


            void record(
                std::byte* destination,
                const void* source,
                std::size_t size
            )
            {
                if (memory_.empty())
                    return;

                const std::less<const std::byte*> before;

                const auto* begin = memory_.data();
                const auto* end = begin + memory_.size();

                // Ignore temporary serialization buffers.

                if (before(destination, begin) ||
                    !before(destination, end))
                    return;

                const auto offset = static_cast<std::size_t>(
                    destination - begin
                );

                if (size > memory_.size() - offset)
                    std::terminate();

                ++stores;
                const auto* bytes =
                    static_cast<const std::byte*>(source);

                for (std::size_t i = 0; i < size; ++i) {
                    writes_.push_back(ByteWrite{
                        .offset = offset + i,
                        .value = bytes[i]
                    });
                }
            }

            std::size_t stores{};

        private:

            MutableBlob memory_;

            std::vector<ByteWrite> writes_;
        };


        WriteTrace trace;

    } // namespace


    void fault::start(MutableBlob memory)
    {
        trace.start(memory);
    }


    std::vector<fault::ByteWrite> fault::stop() noexcept
    {
        return trace.stop();
    }


    std::size_t fault::store_count() noexcept
    {
        return trace.stores;
    }


    // Test implementation linked instead of the production inline
    // implementation.

    void store_bytes(
        std::byte* destination,
        const void* source,
        std::size_t size
    ) noexcept
    {
        trace.record(destination, source, size);

        std::memcpy(destination, source, size);
    }


    namespace {

        [[nodiscard]]
        std::vector<counter_t> get_counters(
            const RingBuffer& ring
        )
        {
            std::vector<counter_t> result;

            const auto state = ring.state();

            if (!state || state->empty())
                return result;

            auto position = ring.first();

            for (std::uint64_t i = 0; i < state->count; ++i) {
                if (!position)
                    break;

                result.push_back(
                    position->record.counter()
                );

                position = ring.next(*position);
            }

            return result;
        }


        void expect_valid_ring(const RingBuffer& ring)
        {
            ASSERT_EQ(ring.validate(), RingError::none);

            const auto state = ring.state();

            ASSERT_TRUE(state);
            ASSERT_FALSE(state->pending());

            if (state->empty()) {
                EXPECT_FALSE(ring.first());
                EXPECT_FALSE(ring.last());

                return;
            }

            auto forward = ring.first();
            auto backward = ring.last();

            ASSERT_TRUE(forward);
            ASSERT_TRUE(backward);

            const auto first_offset = forward->offset;
            const auto last_offset = backward->offset;

            counter_t previous{};

            for (std::uint64_t i = 0; i < state->count; ++i) {
                ASSERT_TRUE(forward);
                ASSERT_TRUE(backward);

                EXPECT_GT(
                    forward->record.counter(),
                    previous
                );

                previous = forward->record.counter();

                EXPECT_TRUE(
                    check_integrity(forward->record)
                );

                EXPECT_TRUE(
                    check_integrity(backward->record)
                );

                forward = ring.next(*forward);
                backward = ring.prev(*backward);
            }

            ASSERT_TRUE(forward);
            ASSERT_TRUE(backward);

            EXPECT_EQ(forward->offset, first_offset);
            EXPECT_EQ(backward->offset, last_offset);
        }


        void expect_repair_idempotent(Memory& memory)
        {
            RingBuffer ring{memory};

            ASSERT_TRUE(ring.repair());

            expect_valid_ring(ring);

            const auto original = memory;

            ASSERT_TRUE(ring.repair());

            EXPECT_EQ(memory, original);
        }


        void expect_writable(Memory& memory)
        {
            RingBuffer ring{memory};

            const auto state = ring.state();

            ASSERT_TRUE(state);

            const auto previous = state->counter;

            const auto result = ring.write(
                LogEntry{.message = "After crash"}
            );

            ASSERT_TRUE(result);

            EXPECT_GT(result.counter, previous);

            expect_valid_ring(ring);
        }


        template<class Check>
        void check_crashes(
            Blob original,
            const History& history,
            Check check
        )
        {
            ASSERT_FALSE(history.empty());

            replay_crashes(original, history, [&](
                Blob damaged,
                std::size_t step
            ) {
                SCOPED_TRACE(step);

                Memory copy(
                    damaged.begin(),
                    damaged.end()
                );

                RingBuffer restored{copy};

                ASSERT_TRUE(restored.repair());

                expect_valid_ring(restored);

                check(restored);

                expect_repair_idempotent(copy);
                expect_writable(copy);
            });
        }


        class RingCrashTest : public ::testing::Test {

        protected:

            Memory memory;

            RingBuffer ring;


            RingCrashTest()
                : memory(header_size + 1024),
                  ring(memory)
            {
            }


            void SetUp() override
            {
                ASSERT_EQ(
                    ring.initialize(),
                    RingError::none
                );
            }


            [[nodiscard]]
            WriteResult write(std::string_view message)
            {
                return ring.write(
                    LogEntry{.message = message}
                );
            }
        };

    } // namespace


    // ------------------------------------------------------------
    // Normal append
    // ------------------------------------------------------------

    TEST_F(RingCrashTest, AppendWithoutEviction)
    {
        ASSERT_TRUE(write("A"));
        ASSERT_TRUE(write("B"));
        ASSERT_TRUE(write("C"));

        const auto original = memory;

        const auto history = capture(memory, [&] {
            const auto result = write("D");

            EXPECT_TRUE(result);
            EXPECT_EQ(result.evicted, 0u);
        });

        check_crashes(original, history, [](const RingBuffer& restored) {
            const auto counters = get_counters(restored);

            const std::vector<counter_t> before{1, 2, 3};
            const std::vector<counter_t> after{1, 2, 3, 4};

            EXPECT_TRUE(
                counters == before ||
                counters == after
            );
        });
    }


    // ------------------------------------------------------------
    // First append
    // ------------------------------------------------------------

    TEST_F(RingCrashTest, FirstRecord)
    {
        const auto original = memory;

        const auto history = capture(memory, [&] {
            EXPECT_TRUE(ring.write(LogEntry{
                .time_base = 100,
                .monotonic_ns = 200,
                .pid = 300,
                .tid = 400,
                .hostname = "station",
                .process = "worker",
                .message = "First"
            }));
        });

        check_crashes(original, history, [](const RingBuffer& restored) {
            const auto state = restored.state();

            ASSERT_TRUE(state);

            EXPECT_LE(state->count, 1u);

            if (!state->empty()) {
                const auto first = restored.first();

                ASSERT_TRUE(first);

                EXPECT_EQ(
                    first->record.message(),
                    "First"
                );

                const auto& entry = first->record;
                EXPECT_EQ(entry.time_base(), 100u);
                EXPECT_EQ(entry.monotonic_ns(), 200u);
                EXPECT_EQ(entry.pid(), 300u);
                EXPECT_EQ(entry.tid(), 400u);
                EXPECT_EQ(entry.hostname(), "station");
                EXPECT_EQ(entry.process(), "worker");

                EXPECT_EQ(
                    first->record.counter(),
                    1u
                );
            }
        });
    }


    // ------------------------------------------------------------
    // Multiple evictions
    // ------------------------------------------------------------

    TEST(RingCrashBoundaryTest, MultipleEvictions)
    {
        constexpr auto payload_size = 20;

        constexpr auto total_record_size =
            record_size + payload_size;

        Memory memory(
            header_size + 4 * total_record_size
        );

        RingBuffer ring{memory};

        ASSERT_EQ(ring.initialize(), RingError::none);

        for (char ch : {'A', 'B', 'C', 'D'}) {
            const std::string message(payload_size, ch);

            ASSERT_TRUE(ring.write(
                LogEntry{.message = message}
            ));
        }

        ASSERT_EQ(ring.validate(), RingError::none);

        const auto original = memory;

        const std::string message(
            payload_size + 10,
            'E'
        );

        const auto history = capture(memory, [&] {
            const auto result = ring.write(
                LogEntry{.message = message}
            );

            EXPECT_TRUE(result);

            EXPECT_EQ(result.evicted, 2u);
            EXPECT_EQ(result.offset, 0u);
        });

        check_crashes(original, history, [](const RingBuffer& restored) {
            const auto counters = get_counters(restored);

            const std::vector<counter_t> initial{1, 2, 3, 4};
            const std::vector<counter_t> first{2, 3, 4};
            const std::vector<counter_t> second{3, 4};
            const std::vector<counter_t> completed{3, 4, 5};

            EXPECT_TRUE(
                counters == initial ||
                counters == first ||
                counters == second ||
                counters == completed
            );

            EXPECT_NE(
                std::ranges::find(counters, 3),
                counters.end()
            );

            EXPECT_NE(
                std::ranges::find(counters, 4),
                counters.end()
            );
        });
    }


    // ------------------------------------------------------------
    // Complete eviction
    // ------------------------------------------------------------

    TEST(RingCrashBoundaryTest, CompleteEviction)
    {
        Memory memory(
            header_size + 3 * record_size
        );

        RingBuffer ring{memory};

        ASSERT_EQ(ring.initialize(), RingError::none);

        ASSERT_TRUE(ring.write({}));
        ASSERT_TRUE(ring.write({}));
        ASSERT_TRUE(ring.write({}));

        const auto original = memory;

        const std::string message(
            2 * record_size,
            'X'
        );

        const auto history = capture(memory, [&] {
            const auto result = ring.write(
                LogEntry{.message = message}
            );

            EXPECT_TRUE(result);
            EXPECT_EQ(result.evicted, 3u);
        });

        check_crashes(original, history, [](const RingBuffer& restored) {
            const auto counters = get_counters(restored);

            const std::vector<counter_t> initial{1, 2, 3};
            const std::vector<counter_t> first{2, 3};
            const std::vector<counter_t> second{3};
            const std::vector<counter_t> completed{4};

            EXPECT_TRUE(
                counters == initial ||
                counters == first ||
                counters == second ||
                counters.empty() ||
                counters == completed
            );
        });
    }


    // ------------------------------------------------------------
    // Recovery of damaged payload
    // ------------------------------------------------------------

    TEST_F(RingCrashTest, RepairDamagedPayload)
    {
        ASSERT_TRUE(write("A"));

        const auto b = write("B");

        ASSERT_TRUE(b);

        ASSERT_TRUE(write("C"));
        ASSERT_TRUE(write("D"));

        memory[
            RingState::serialized_size + b.offset + record_size
        ] ^= std::byte{1};

        ASSERT_NE(ring.validate(), RingError::none);

        const auto original = memory;

        const auto history = capture(memory, [&] {
            const auto result = ring.repair();

            EXPECT_TRUE(result);
            EXPECT_EQ(result.recovered, 3u);
        });

        check_crashes(original, history, [](const RingBuffer& restored) {
            const std::vector<counter_t> expected{1, 3, 4};

            EXPECT_EQ(
                get_counters(restored),
                expected
            );
        });
    }


    // ------------------------------------------------------------
    // Recovery of damaged links
    // ------------------------------------------------------------

    TEST_F(RingCrashTest, RepairDamagedLinks)
    {
        ASSERT_TRUE(write("A"));

        const auto b = write("B");

        ASSERT_TRUE(b);

        ASSERT_TRUE(write("C"));
        ASSERT_TRUE(write("D"));

        using H = RecordHeader;

        const auto base = RingState::serialized_size + b.offset;

        memory[
            base + H::Layout::offset<&H::prev>()
        ] ^= std::byte{0xFF};

        memory[
            base + H::Layout::offset<&H::next>()
        ] ^= std::byte{0xFF};

        const auto original = memory;

        const auto history = capture(memory, [&] {
            const auto result = ring.repair();

            EXPECT_TRUE(result);
            EXPECT_EQ(result.recovered, 4u);
        });

        check_crashes(original, history, [](const RingBuffer& restored) {
            const std::vector<counter_t> expected{1, 2, 3, 4};

            EXPECT_EQ(
                get_counters(restored),
                expected
            );
        });
    }


    // ------------------------------------------------------------
    // Recovery without state copies
    // ------------------------------------------------------------

    TEST_F(RingCrashTest, OnlyPendingReservationSurvivesRepeatedRepair)
    {
        ASSERT_TRUE(ring.write({.message = "keep"}));
        const auto last = ring.write({.message = "lost"});
        ASSERT_TRUE(last);
        // Only the trailing reservation still knows counter 2.
        std::fill_n(memory.begin(), RingState::serialized_size, std::byte{});
        memory[RingState::serialized_size + last.offset] ^= std::byte{1};
        ASSERT_TRUE(ring.state()->pending());
        const auto damaged = memory;
        const auto history = fault::capture(memory, [&] { ASSERT_TRUE(ring.repair()); });
        ASSERT_FALSE(history.empty());
        fault::replay_crashes(damaged, history, [&](Blob image, std::size_t step) {
            SCOPED_TRACE(step);
            fault::Memory bytes(image.begin(), image.end());
            RingBuffer restored{bytes};
            ASSERT_TRUE(restored.repair());
            ASSERT_EQ(restored.validate(), RingError::none);
            ASSERT_EQ(restored.state()->count, 1u);
            EXPECT_EQ(restored.first()->record.message(), "keep");
            EXPECT_EQ(restored.write({}).counter, 3u);
        });
    }


    TEST_F(RingCrashTest, RepairDestroyedHeader)
    {
        ASSERT_TRUE(write("A"));
        ASSERT_TRUE(write("B"));
        ASSERT_TRUE(write("C"));
        ASSERT_TRUE(write("D"));

        fixture::erase_states(memory, std::byte{0xFF});

        ASSERT_FALSE(ring.state());

        const auto original = memory;

        const auto history = capture(memory, [&] {
            const auto result = ring.repair();

            EXPECT_TRUE(result);
            EXPECT_TRUE(result.state_lost);
        });

        check_crashes(original, history, [](const RingBuffer& restored) {
            const std::vector<counter_t> expected{1, 2, 3, 4};

            EXPECT_EQ(
                get_counters(restored),
                expected
            );
        });
    }


    // ------------------------------------------------------------
    // Wrapped ring with holes
    // ------------------------------------------------------------

    TEST(RingCrashBoundaryTest, RepairWrappedRingWithHoles)
    {
        Memory memory(
            header_size + 8 * (record_size + 1)
        );

        RingBuffer ring{memory};

        ASSERT_EQ(ring.initialize(), RingError::none);

        for (int i = 0; i < 13; ++i) {
            ASSERT_TRUE(ring.write(
                LogEntry{.message = "X"}
            ));
        }

        ASSERT_EQ(ring.validate(), RingError::none);

        const auto state = ring.state();

        ASSERT_TRUE(state);

        ASSERT_GT(state->first, state->last);

        auto position = ring.first();

        ASSERT_TRUE(position);

        std::vector<counter_t> expected;
        std::vector<offset_t> damaged_offsets;

        for (std::uint64_t i = 0; i < state->count; ++i) {
            ASSERT_TRUE(position);

            if (i == 1 || i == 4)
                damaged_offsets.push_back(position->offset);
            else
                expected.push_back(
                    position->record.counter()
                );

            position = ring.next(*position);
        }

        for (auto offset : damaged_offsets)
            memory[
                RingState::serialized_size + offset + record_size
            ] ^= std::byte{1};

        const auto original = memory;

        const auto history = capture(memory, [&] {
            const auto result = ring.repair();

            EXPECT_TRUE(result);
            EXPECT_EQ(result.recovered, expected.size());
        });

        check_crashes(original, history, [&](const RingBuffer& restored) {
            EXPECT_EQ(
                get_counters(restored),
                expected
            );
        });
    }


    // ------------------------------------------------------------
    // Crash during write followed by crash during recovery
    // ------------------------------------------------------------

    TEST_F(RingCrashTest, CrashDuringWriteAndRepair)
    {
        ASSERT_TRUE(write("A"));
        ASSERT_TRUE(write("B"));
        ASSERT_TRUE(write("C"));

        const auto original = memory;

        const auto write_history = capture(memory, [&] {
            EXPECT_TRUE(write("D"));
        });

        ASSERT_FALSE(write_history.empty());

        replay_crashes(original, write_history, [&](
            Blob first_crash,
            std::size_t write_step
        ) {
            SCOPED_TRACE(write_step);

            Memory intermediate(
                first_crash.begin(),
                first_crash.end()
            );

            RingBuffer interrupted{intermediate};

            if (interrupted.validate() == RingError::none)
                return;

            const auto repair_history = capture(
                intermediate,
                [&] {
                    EXPECT_TRUE(interrupted.repair());
                }
            );

            ASSERT_FALSE(repair_history.empty());

            replay_crashes(first_crash, repair_history, [&](
                Blob second_crash,
                std::size_t repair_step
            ) {
                SCOPED_TRACE(repair_step);

                Memory copy(
                    second_crash.begin(),
                    second_crash.end()
                );

                RingBuffer restored{copy};

                ASSERT_TRUE(restored.repair());

                ASSERT_EQ(
                    restored.validate(),
                    RingError::none
                );

                const auto counters = get_counters(restored);

                const std::vector<counter_t> before{1, 2, 3};
                const std::vector<counter_t> after{1, 2, 3, 4};

                EXPECT_TRUE(
                    counters == before ||
                    counters == after
                );
            });
        });
    }


} // namespace logweaver::impl
