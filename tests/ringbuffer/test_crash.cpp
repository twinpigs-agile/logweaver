#include <gtest/gtest.h>

#include "../../src/ringbuffer/ringbuffer.hpp"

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


        struct ByteWrite {

            std::size_t offset{};

            std::byte value{};
        };


        class WriteTrace {

        public:

            void start(MutableBlob memory)
            {
                memory_ = memory;

                writes_.clear();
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

                const auto* bytes =
                    static_cast<const std::byte*>(source);

                for (std::size_t i = 0; i < size; ++i) {
                    writes_.push_back(ByteWrite{
                        .offset = offset + i,
                        .value = bytes[i]
                    });
                }
            }

        private:

            MutableBlob memory_;

            std::vector<ByteWrite> writes_;
        };


        WriteTrace trace;

    } // namespace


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

        using Memory = std::vector<std::byte>;

        using History = std::vector<ByteWrite>;


        template<class Operation>
        [[nodiscard]]
        History capture(
            MutableBlob memory,
            Operation operation
        )
        {
            trace.start(memory);

            operation();

            return trace.stop();
        }


        template<class Callback>
        void replay_crashes(
            Blob original,
            const History& history,
            Callback callback
        )
        {
            Memory memory(
                original.begin(),
                original.end()
            );

            std::size_t step{};

            callback(Blob{memory}, step);

            for (const auto& write : history) {
                memory[write.offset] = write.value;

                ++step;

                callback(Blob{memory}, step);
            }
        }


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
                    position->record.header.counter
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
                    forward->record.header.counter,
                    previous
                );

                previous = forward->record.header.counter;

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
                .utc_time = 100,
                .sort_time = 200,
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
                    first->record.entry.message,
                    "First"
                );

                const auto& entry = first->record.entry;
                EXPECT_EQ(entry.utc_time, 100u);
                EXPECT_EQ(entry.sort_time, 200u);
                EXPECT_EQ(entry.pid, 300u);
                EXPECT_EQ(entry.tid, 400u);
                EXPECT_EQ(entry.hostname, "station");
                EXPECT_EQ(entry.process, "worker");

                EXPECT_EQ(
                    first->record.header.counter,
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
            header_size + b.offset + record_size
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

        const auto base = header_size + b.offset;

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

    TEST_F(RingCrashTest, RepairDestroyedHeader)
    {
        ASSERT_TRUE(write("A"));
        ASSERT_TRUE(write("B"));
        ASSERT_TRUE(write("C"));
        ASSERT_TRUE(write("D"));

        std::fill_n(
            memory.begin(),
            header_size,
            std::byte{0xFF}
        );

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
                    position->record.header.counter
                );

            position = ring.next(*position);
        }

        for (auto offset : damaged_offsets)
            memory[
                header_size + offset + record_size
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
