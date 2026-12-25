#include <gtest/gtest.h>

#include "../../src/ringbuffer/ringbuffers.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <limits>
#include <random>
#include <string>
#include <vector>


namespace logweaver::impl {

    namespace {

        using Memory = std::vector<std::byte>;
        using Counters = std::vector<counter_t>;

        constexpr auto minimum = RingBuffer::minimum_size;
        constexpr auto header = RingHeader::serialized_size;
        constexpr auto maximum = std::numeric_limits<counter_t>::max();

        static_assert(sizeof(RingBuffers) == sizeof(MutableBlob));


        Counters collect(RingCursor cursor)
        {
            Counters result;

            while (const auto item = cursor.next())
                result.push_back(item->position.record.header.counter);

            EXPECT_EQ(cursor.error(), RingError::none);
            return result;
        }


        class CollectionTest : public ::testing::Test {

        protected:

            static constexpr std::array<std::uint64_t, 5> sizes{
                minimum, header + 200, header + 300, header + 400, header + 500
            };

            Memory memory = Memory(*RingBuffers::required_size(sizes));
            RingBuffers rings{memory};
            std::array<RingCursor::Slot, 5> slots{};

            void SetUp() override
            {
                ASSERT_EQ(rings.initialize(sizes), RingError::none);
            }
        };

    } // namespace


    TEST(CollectionConfigTest, RejectBeforeMutation)
    {
        Memory memory(500, std::byte{0xAB});
        const auto original = memory;
        RingBuffers rings{memory};

        for (const Counters& sizes : {Counters{}, Counters{0}, Counters{minimum - 1},
                                      Counters{minimum, maximum}, Counters{maximum}}) {
            EXPECT_FALSE(RingBuffers::required_size(sizes));
            EXPECT_EQ(rings.initialize(sizes), RingError::invalid_configuration);
            EXPECT_EQ(memory, original);
        }

        EXPECT_EQ(rings.initialize(Counters{501}), RingError::buffer_too_small);
        EXPECT_EQ(memory, original);
    }


    TEST(CollectionConfigTest, MinimumUnalignedAndRelocated)
    {
        const Counters sizes{minimum};
        const auto length = *RingBuffers::required_size(sizes);
        ASSERT_EQ(length, 160 + minimum);

        Memory memory(length + 2, std::byte{0x5A});
        auto bytes = MutableBlob{memory}.subspan(1, length);
        RingBuffers rings{bytes};
        ASSERT_EQ(rings.initialize(sizes), RingError::none);
        ASSERT_TRUE(rings.write(0, {}));
        EXPECT_EQ(RingBuffers{bytes}.counter(), 1u);

        Memory copy(bytes.begin(), bytes.end());
        RingBuffers moved{copy};
        EXPECT_EQ(moved.validate(), RingError::none);
        EXPECT_EQ(moved.write(0, {}).counter, 2u);
        EXPECT_EQ(moved.total_count(), 1u);
        EXPECT_EQ(rings.counter(), 1u);
        EXPECT_EQ(memory.front(), std::byte{0x5A});
        EXPECT_EQ(memory.back(), std::byte{0x5A});
    }


    TEST_F(CollectionTest, PreflightAndReadOnlyViews)
    {
        EXPECT_EQ(rings.size(), 5u);
        EXPECT_EQ(rings.total_count(), 0u);
        EXPECT_TRUE(collect(rings.forward(slots)).empty());
        EXPECT_TRUE(collect(rings.reverse(slots)).empty());

        for (std::size_t index = 0; index < sizes.size(); ++index) {
            ASSERT_TRUE(rings.buffer(index));
            EXPECT_EQ(rings.buffer(index)->capacity(), sizes[index] - header);
        }

        const auto original = memory;
        EXPECT_FALSE(rings.buffer(5));
        EXPECT_EQ(rings.write(5, {}).error, RingError::invalid_index);
        EXPECT_EQ(rings.write(0, {.message = "x"}).error, RingError::record_too_large);
        EXPECT_EQ(rings.write(4, {.blob = Blob{memory}.subspan(64, 1)}).error,
                  RingError::overlapping_source);
        EXPECT_EQ(rings.write(4, {.blob = Blob{memory}.last(1)}).error,
                  RingError::overlapping_source);
        const std::string invalid(65536, 'x');
        EXPECT_EQ(rings.write(1, {.hostname = invalid}).error, RingError::invalid_entry);
        EXPECT_EQ(rings.counter(), 0u);
        EXPECT_EQ(memory, original);

        EXPECT_EQ(rings.forward({}).error(), RingError::insufficient_workspace);
        EXPECT_EQ(rings.reverse(slots, std::array<std::size_t, 1>{5}).error(),
                  RingError::invalid_index);
    }


    TEST_F(CollectionTest, MergeGapsSubsetAndTime)
    {
        constexpr std::array<std::size_t, 9> order{2, 3, 3, 4, 2, 4, 4, 3, 2};

        for (std::size_t index = 0; index < order.size(); ++index) {
            const auto result = rings.write(order[index], {.sort_time = index % 3});
            ASSERT_TRUE(result);
            EXPECT_EQ(result.counter, index + 1);
        }

        EXPECT_EQ(rings.total_count(), 9u);
        EXPECT_EQ(collect(rings.forward(slots)), (Counters{1,2,3,4,5,6,7,8,9}));
        EXPECT_EQ(collect(rings.reverse(slots)), (Counters{9,8,7,6,5,4,3,2,1}));
        EXPECT_EQ(collect(rings.forward(slots, 6)), (Counters{7,8,9}));

        const std::array<std::size_t, 2> subset{4, 2};
        EXPECT_EQ(collect(rings.forward(slots, subset, 2)), (Counters{4,5,6,7,9}));
        EXPECT_EQ(collect(rings.reverse(slots, subset)), (Counters{9,7,6,5,4,1}));

        auto latest = rings.reverse(slots);
        EXPECT_EQ(latest.next()->index, 2u);
        EXPECT_EQ(latest.next()->index, 3u);
        EXPECT_EQ(latest.next()->index, 4u);

        const auto reader = rings.buffer(2);
        ASSERT_TRUE(reader);
        EXPECT_EQ(reader->find_after(2)->record.header.counter, 5u);
        EXPECT_EQ(reader->find_after_time(1)->record.header.counter, 9u);
        EXPECT_EQ(reader->next(*reader->first())->record.header.counter, 5u);
        EXPECT_EQ(reader->prev(*reader->last())->record.header.counter, 5u);
        EXPECT_EQ(reader->from_end(2)->record.header.counter, 1u);
        EXPECT_EQ(rings.validate(), RingError::none);
    }


    TEST_F(CollectionTest, IndependentEviction)
    {
        ASSERT_TRUE(rings.write(1, {}));
        ASSERT_TRUE(rings.write(4, {}));
        const auto before = memory;

        for (counter_t number = 3; number <= 1002; ++number) {
            const auto result = rings.write(0, {});
            ASSERT_TRUE(result);
            EXPECT_EQ(result.counter, number);
            EXPECT_EQ(result.evicted, number > 3 ? 1u : 0u);
        }

        EXPECT_TRUE(std::equal(memory.begin() + 320 + minimum, memory.end(),
                               before.begin() + 320 + minimum));
        EXPECT_EQ(collect(rings.forward(slots)), (Counters{1,2,1002}));
        EXPECT_EQ(rings.validate(), RingError::none);
    }


    TEST_F(CollectionTest, GlobalCopiesAndOverflow)
    {
        ASSERT_TRUE(rings.write(0, {}));

        for (auto offset : {64, 92}) {
            memory[offset] ^= std::byte{1};
            EXPECT_FALSE(rings.counter());
            ASSERT_TRUE(rings.repair().state_reconstructed);
            EXPECT_EQ(rings.counter(), 1u);
        }

        for (auto offset : {64, 92}) {
            auto bytes = MutableBlob{memory}.subspan(offset, 28);
            write_at(bytes, 8, maximum);
            write_at(bytes, 16, maximum);
            write_at(bytes, 24, crc32(bytes.first(24)));
        }

        const auto before = memory;
        EXPECT_EQ(rings.write(1, {}).error, RingError::counter_overflow);
        EXPECT_EQ(memory, before);
    }


    TEST_F(CollectionTest, ConfigurationLossAndVersion)
    {
        ASSERT_TRUE(rings.write(2, {}));
        const auto healthy = memory;

        memory[120] ^= std::byte{1};
        ASSERT_TRUE(rings.repair().configuration_restored);
        EXPECT_EQ(memory, healthy);

        std::fill_n(memory.begin(), 64, std::byte{});
        const auto damaged = memory;
        EXPECT_EQ(rings.repair().error, RingError::configuration_lost);
        EXPECT_EQ(memory, damaged);
        ASSERT_TRUE(rings.repair(sizes));
        EXPECT_EQ(memory, healthy);

        memory[7] = std::byte{2};
        write_at(memory, 28, crc32(Blob{memory}.first(28)));
        EXPECT_EQ(rings.validate(), RingError::unsupported_version);
        EXPECT_EQ(rings.repair(sizes).error, RingError::unsupported_version);
    }


    TEST_F(CollectionTest, RejectWrongFallbackAndOverlap)
    {
        memory[120] ^= std::byte{1};
        memory[220] ^= std::byte{1};
        auto wrong = sizes;
        std::swap(wrong[0], wrong[1]);
        const auto damaged = memory;
        EXPECT_EQ(rings.repair(wrong).error, RingError::invalid_configuration);
        EXPECT_EQ(memory, damaged);
        ASSERT_TRUE(rings.repair(sizes));

        // Make both CRC-valid descriptors point at the first ring.
        for (std::size_t copy = 0; copy < 2; ++copy) {
            auto config = MutableBlob{memory}.subspan(copy * 32, 32);
            auto table = MutableBlob{memory}.subspan(120 + copy * 100, 100);

            std::copy_n(table.begin(), 20, table.begin() + 20);
            Crc32 checksum;

            for (std::size_t offset = 0; offset < 100; offset += 20)
                checksum.append(table.subspan(offset, 16));

            write_at(config, 24, checksum.value());
            write_at(config, 28, crc32(config.first(28)));
        }

        const auto overlapping = memory;
        EXPECT_EQ(rings.validate(), RingError::configuration_lost);
        EXPECT_FALSE(rings.write(1, {}));
        EXPECT_EQ(memory, overlapping);
    }


    TEST_F(CollectionTest, RecoverFromRecordsOrWatermarkAlone)
    {
        ASSERT_TRUE(rings.write(0, {}));
        ASSERT_TRUE(rings.write(1, {}));
        ASSERT_TRUE(rings.write(0, {}));

        std::fill_n(memory.begin() + 64, 56, std::byte{});
        std::fill_n(memory.begin() + 320, header, std::byte{});
        const auto recovered = rings.repair();
        ASSERT_TRUE(recovered);
        EXPECT_EQ(recovered.counter, 3u);
        EXPECT_EQ(collect(rings.forward(slots)), (Counters{2,3}));

        std::fill_n(memory.begin() + 64, 56, std::byte{});
        memory[320 + header] ^= std::byte{1};
        ASSERT_TRUE(rings.repair());
        EXPECT_EQ(collect(rings.forward(slots)), (Counters{2}));
        EXPECT_EQ(rings.write(1, {}).counter, 4u);
    }


    TEST(CollectionRecoveryTest, ExhaustedCrcBudgetPreservesGoodRecord)
    {
        const Counters sizes{header + 1200};
        Memory memory(*RingBuffers::required_size(sizes));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(sizes), RingError::none);

        auto region = MutableBlob{memory}.subspan(160);
        auto data = region.subspan(header);

        // Ten overlapping false candidates claim the entire remaining tail.
        for (std::size_t offset = 0; offset < 1000; offset += 100) {
            const RecordHeader candidate{
                .signature = RecordHeader::signature_v3,
                .counter = 1,
                .message_size = static_cast<message_size_t>(1100 - offset)
            };
            write_header(data.subspan(offset), candidate);
        }

        ASSERT_TRUE(write_record(data.subspan(1000), 7, 1000, 1000, {.message = "ok"}));
        std::fill_n(region.begin(), header, std::byte{});
        EXPECT_EQ(RingBuffer{region}.repair().error, RingError::recovery_failed);
        const auto result = rings.repair();
        ASSERT_TRUE(result);
        EXPECT_EQ(result.counter, 7u);
        EXPECT_EQ(result.recovered, 1u);
        const auto surviving = rings.buffer(0)->first();
        ASSERT_TRUE(surviving);
        EXPECT_EQ(surviving->record.entry.message, "ok");
        EXPECT_EQ(rings.write(0, {}).counter, 8u);
    }


    TEST_F(CollectionTest, MultipleDamagedRingsAndHoles)
    {
        for (auto index : {3, 4, 3, 4, 3, 4, 3, 4, 4})
            ASSERT_TRUE(rings.write(index, {}));

        const auto fourth = memory.size() - sizes[4] - sizes[3] + header;
        const auto fifth = memory.size() - sizes[4] + header;
        memory[fourth + 8] ^= std::byte{1};
        memory[fourth + 100 + 68] ^= std::byte{1};
        memory[fifth + 100 + 68] ^= std::byte{1};
        memory[fifth + 300 + 68] ^= std::byte{1};
        std::fill_n(memory.begin() + 64, 56, std::byte{});

        EXPECT_NE(rings.validate(), RingError::none);
        const auto repaired = rings.repair();
        ASSERT_TRUE(repaired);
        EXPECT_EQ(repaired.buffers, 5u);
        EXPECT_EQ(repaired.recovered, 6u);
        EXPECT_EQ(repaired.discarded, 3u);
        EXPECT_EQ(repaired.counter, 9u);
        EXPECT_EQ(collect(rings.forward(slots)), (Counters{1,2,5,6,7,9}));
        EXPECT_EQ(collect(rings.reverse(slots)), (Counters{9,7,6,5,2,1}));

        const auto before = memory;
        EXPECT_TRUE(rings.repair());
        EXPECT_EQ(memory, before);
        EXPECT_EQ(rings.write(0, {}).counter, 10u);
    }


    TEST_F(CollectionTest, DuplicateAndCorruptCursor)
    {
        ASSERT_TRUE(rings.write(0, {}));
        ASSERT_TRUE(rings.write(1, {}));

        const auto offset = 320 + minimum + header;
        ASSERT_TRUE(write_record(MutableBlob{memory}.subspan(offset), 1, 0, 0, {}));
        EXPECT_EQ(rings.validate(), RingError::duplicate_counter);
        auto cursor = rings.forward(slots);
        EXPECT_FALSE(cursor.next());
        EXPECT_EQ(cursor.error(), RingError::duplicate_counter);

        memory[offset] ^= std::byte{1};
        auto broken = rings.reverse(slots);
        EXPECT_FALSE(broken.next());
        EXPECT_NE(broken.error(), RingError::none);
    }


    TEST(CollectionRecoveryTest, EveryByteAndRandomMemory)
    {
        const Counters sizes{minimum + 1, minimum + 2};
        const auto length = *RingBuffers::required_size(sizes);
        Memory original(length + 2, std::byte{0xAA});
        RingBuffers rings{MutableBlob{original}.subspan(1, length)};
        ASSERT_EQ(rings.initialize(sizes), RingError::none);
        ASSERT_TRUE(rings.write(0, {.message = "x"}));
        ASSERT_TRUE(rings.write(1, {.message = "yy"}));

        for (std::size_t index = 1; index <= length; ++index) {
            SCOPED_TRACE(index);
            auto copy = original;
            copy[index] ^= std::byte{1};
            RingBuffers restored{MutableBlob{copy}.subspan(1, length)};
            const auto repaired = restored.repair();
            ASSERT_TRUE(repaired);
            EXPECT_EQ(repaired.counter, 2u);
            EXPECT_GE(repaired.recovered, 1u);
            EXPECT_EQ(restored.validate(), RingError::none);
            const auto healthy = copy;
            ASSERT_TRUE(restored.repair());
            EXPECT_EQ(copy, healthy);
            ASSERT_EQ(restored.write(0, {}).counter, 3u);
            EXPECT_EQ(copy.front(), original.front());
            EXPECT_EQ(copy.back(), original.back());
        }

        std::mt19937 random{12345};

        for (int trial = 0; trial < 100; ++trial) {
            Memory bytes(length);

            for (auto& value : bytes)
                value = static_cast<std::byte>(random());

            RingBuffers random_rings{bytes};
            EXPECT_EQ(random_rings.repair().error, RingError::configuration_lost);
            ASSERT_TRUE(random_rings.repair(sizes));
            ASSERT_TRUE(random_rings.write(1, {}));
        }
    }


    TEST_F(CollectionTest, RandomizedIndependentModel)
    {
        std::mt19937 random{0x123456};
        std::array<std::deque<counter_t>, 5> queues;

        for (counter_t number = 1; number <= 10000; ++number) {
            const auto index = random() % sizes.size();
            auto& queue = queues[index];
            const auto result = rings.write(index, {.pid = number, .tid = index});
            ASSERT_TRUE(result);
            ASSERT_EQ(result.counter, number);

            queue.push_back(number);

            if (queue.size() > index + 1)
                queue.pop_front();

            if (number % 25)
                continue;

            Counters expected;

            for (const auto& events : queues)
                expected.insert(expected.end(), events.begin(), events.end());

            std::sort(expected.begin(), expected.end());

            for (bool reverse : {false, true}) {
                if (reverse)
                    std::reverse(expected.begin(), expected.end());

                auto cursor = reverse ? rings.reverse(slots) : rings.forward(slots);

                for (auto value : expected) {
                    const auto item = cursor.next();
                    ASSERT_TRUE(item);
                    EXPECT_EQ(item->position.record.header.counter, value);
                    EXPECT_EQ(item->position.record.entry.pid, value);
                    EXPECT_EQ(item->position.record.entry.tid, item->index);
                    EXPECT_NE(std::ranges::find(queues[item->index], value),
                              queues[item->index].end());
                }

                ASSERT_FALSE(cursor.next());
                ASSERT_EQ(cursor.error(), RingError::none);
            }
        }

        EXPECT_EQ(rings.validate(), RingError::none);
    }


} // namespace logweaver::impl
