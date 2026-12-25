#include <gtest/gtest.h>

#include "../../src/ringbuffer/ringbuffers.hpp"
#include "write_trace.hpp"

#include <algorithm>
#include <array>


namespace logweaver::impl {

    namespace {

        using namespace fault;

        constexpr std::array<std::uint64_t, 2> sizes{
            RingHeader::serialized_size + 210, RingBuffer::minimum_size + 4
        };


        class CollectionCrashTest : public ::testing::Test {

        protected:

            Memory memory = Memory(*RingBuffers::required_size(sizes));
            RingBuffers rings{memory};

            void SetUp() override
            {
                ASSERT_EQ(rings.initialize(sizes), RingError::none);
            }


            void check(
                Blob before,
                const History& history,
                counter_t floor,
                bool protected_ring
            )
            {
                ASSERT_FALSE(history.empty());

                replay_crashes(before, history, [&](Blob snapshot, std::size_t step) {
                    SCOPED_TRACE(step);
                    Memory copy(snapshot.begin(), snapshot.end());
                    RingBuffers restored{copy};

                    auto minimum = floor;

                    if (const auto value = restored.counter())
                        minimum = std::max(minimum, *value);

                    for (auto offset : {64, 92}) {
                        const auto bytes = snapshot.subspan(offset, 28);

                        if (read_at<std::uint32_t>(bytes, 24) == crc32(bytes.first(24)))
                            minimum = std::max(minimum, read_at<counter_t>(bytes, 16));
                    }

                    const auto repaired = restored.repair();
                    ASSERT_TRUE(repaired);
                    ASSERT_GE(repaired.counter, minimum);
                    ASSERT_EQ(restored.validate(), RingError::none);

                    std::array<RingCursor::Slot, 2> slots{};
                    auto cursor = restored.forward(slots);
                    counter_t previous{};

                    while (const auto item = cursor.next()) {
                        const auto& record = item->position.record;
                        ASSERT_TRUE(check_integrity(record));
                        ASSERT_GT(record.header.counter, previous);
                        previous = record.header.counter;
                    }

                    ASSERT_EQ(cursor.error(), RingError::none);
                    ASSERT_LE(previous, repaired.counter);

                    const auto healthy = copy;
                    ASSERT_TRUE(restored.repair());
                    ASSERT_EQ(copy, healthy);

                    const auto written = restored.write(0, {.message = "next"});
                    ASSERT_TRUE(written);
                    ASSERT_EQ(written.counter, repaired.counter + 1);
                    ASSERT_EQ(restored.validate(), RingError::none);

                    if (protected_ring) {
                        ASSERT_TRUE(std::equal(
                            before.end() - sizes[1], before.end(),
                            copy.end() - sizes[1]
                        ));
                        const auto last = restored.buffer(1)->last();
                        ASSERT_TRUE(last);
                        EXPECT_EQ(last->record.entry.message, "safe");
                    }
                });
            }


            void interrupt_write(std::string_view text, bool protected_ring)
            {
                const auto before = memory;
                const auto floor = rings.counter();
                ASSERT_TRUE(floor);

                const auto history = capture(memory, [&] {
                    ASSERT_TRUE(rings.write(0, {.message = text}));
                });

                check(before, history, *floor, protected_ring);
            }
        };

    } // namespace


    TEST_F(CollectionCrashTest, ReservationAppendWrapAndEviction)
    {
        interrupt_write("one", false);
        ASSERT_TRUE(rings.write(1, {.message = "safe"}));
        interrupt_write("two", true);
        interrupt_write("three", true);
        interrupt_write("large event", true);
    }


    TEST_F(CollectionCrashTest, RestoreGlobalAndLocal)
    {
        ASSERT_TRUE(rings.write(1, {.message = "safe"}));
        ASSERT_TRUE(rings.write(0, {.message = "event"}));

        std::fill_n(memory.begin() + 64, 56, std::byte{});
        memory[120] ^= std::byte{1};
        memory[200 + RingHeader::serialized_size + 8] ^= std::byte{1};

        const auto before = memory;
        const auto history = capture(memory, [&] {
            ASSERT_TRUE(rings.repair());
        });

        check(before, history, 2, true);
    }


    TEST_F(CollectionCrashTest, InterruptedRepairAfterInterruptedWrite)
    {
        ASSERT_TRUE(rings.write(1, {.message = "safe"}));
        ASSERT_TRUE(rings.write(0, {.message = "old"}));

        const auto before = memory;
        const auto writes = capture(memory, [&] {
            ASSERT_TRUE(rings.write(0, {.message = "new"}));
        });

        // Last byte before completion of the individual state publication.
        ASSERT_GT(writes.size(), RingState::serialized_size);
        std::copy(before.begin(), before.end(), memory.begin());

        for (std::size_t step = 0; step + 1 < writes.size(); ++step)
            memory[writes[step].offset] = writes[step].value;

        const auto interrupted = memory;
        const auto repair = capture(memory, [&] {
            ASSERT_TRUE(rings.repair());
        });

        check(interrupted, repair, 3, true);
    }


} // namespace logweaver::impl
