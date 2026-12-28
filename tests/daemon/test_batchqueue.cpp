// File: tests/daemon/test_batchqueue.cpp
#include "../../src/daemon/batchqueue.hpp"
#include "../ringbuffer/storage_fixture.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <future>
#include <stdexcept>
#include <thread>
#include <type_traits>


namespace logweaver::impl::daemon {

    namespace {

        using namespace std::chrono_literals;

        static_assert(!std::is_copy_constructible_v<Batch>);
        static_assert(!std::is_copy_constructible_v<BatchQueue::WriteSlot>);
        static_assert(!std::is_copy_constructible_v<BatchQueue::ReadSlot>);


        TEST(BatchQueueTest, RejectsInvalidCapacityAndPublication)
        {
            EXPECT_THROW(BatchQueue(0, 16), std::invalid_argument);
            BatchQueue queue(1, 16);
            auto slot = queue.acquire_write();
            ASSERT_TRUE(slot);
            EXPECT_EQ(slot.buffer().size(), 16u);
            EXPECT_THROW((void)queue.acquire_write(), std::logic_error);
            EXPECT_THROW((void)slot.publish(0, {}, 17), std::out_of_range);
            ASSERT_TRUE(slot);
            ASSERT_TRUE(slot.publish(0, {}, 16));
            EXPECT_FALSE(slot);
            EXPECT_TRUE(slot.buffer().empty());
            EXPECT_THROW((void)slot.publish(0, {}, 1), std::logic_error);
            auto batch = queue.acquire_read();
            ASSERT_TRUE(batch);
            EXPECT_EQ(batch->bytes().size(), 16u);
            EXPECT_THROW((void)queue.acquire_read(), std::logic_error);
            batch.release();
            EXPECT_FALSE(batch);
        }


        TEST(BatchQueueTest, GrowAfterShortCopyAndPublishWithoutMovingBytes)
        {
            constexpr std::array<std::uint64_t, 2> sizes{RingBuffer::minimum_size, 4096};
            std::vector<std::byte> memory(*RingBuffers::required_size(sizes));
            RingBuffers rings{memory};
            ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
            ASSERT_TRUE(rings.write(1, {}));
            const auto reader = *rings.buffer(1);
            const auto cursor = reader.begin().cursor();
            const auto saved = rings.write(1, {.message = "oversized", .blob = as_blob("payload")});
            ASSERT_TRUE(saved);
            ASSERT_TRUE(rings.write(1, {}));

            BatchQueue queue(1, 0);
            auto slot = queue.acquire_write();
            ASSERT_TRUE(slot);
            EXPECT_TRUE(slot.buffer().empty());
            const auto small = reader.copy_after(cursor, slot.buffer());
            ASSERT_EQ(small.error, RingError::buffer_too_small);
            ASSERT_EQ(small.required_bytes, RecordHeader::serialized_size + 9 + 7);
            EXPECT_EQ(small.cursor, cursor);
            slot.grow(small.required_bytes);
            const auto* address = slot.buffer().data();
            const auto copy = reader.copy_after(small.cursor, slot.buffer());
            ASSERT_TRUE(copy);
            ASSERT_EQ(copy.bytes, small.required_bytes);
            EXPECT_EQ(copy.records, 1u);
            EXPECT_TRUE(copy.more);
            ASSERT_TRUE(slot.publish(1, copy.cursor, copy.bytes));

            // The original storage can now be reused independently.
            ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
            auto batch = queue.acquire_read();
            ASSERT_TRUE(batch);
            EXPECT_EQ(batch->ring_index, 1u);
            EXPECT_EQ(batch->cursor, (ReadCursor{saved.counter, saved.offset}));
            EXPECT_EQ(batch->bytes().data(), address);
            const RecordBatch records{batch->bytes()};
            ASSERT_EQ(records.validate(), RingError::none);
            ASSERT_FALSE(records.empty());
            EXPECT_EQ((*records.begin()).message(), "oversized");
            EXPECT_TRUE(std::ranges::equal((*records.begin()).blob(), as_blob("payload")));
            batch.release();

            auto reused = queue.acquire_write();
            ASSERT_TRUE(reused);
            reused.grow(1);
            EXPECT_EQ(reused.buffer().data(), address);
            EXPECT_EQ(reused.buffer().size(), small.required_bytes);
        }


        TEST(BatchQueueTest, ExplicitAndScopedCancellationKeepTheUnpublishedSlot)
        {
            BatchQueue queue(2, 4);
            auto first = queue.acquire_write();
            first.grow(64);
            const auto* address = first.buffer().data();
            first.cancel();
            EXPECT_FALSE(first);
            {
                auto second = queue.acquire_write();
                EXPECT_EQ(second.buffer().data(), address);
                EXPECT_EQ(second.buffer().size(), 64u);
            }
            auto third = queue.acquire_write();
            EXPECT_EQ(third.buffer().data(), address);
            third.buffer()[0] = std::byte{42};
            ASSERT_TRUE(third.publish(7, {17, 23}, 1));
            queue.close();
            auto batch = queue.acquire_read();
            ASSERT_TRUE(batch);
            ASSERT_EQ(batch->bytes().size(), 1u);
            EXPECT_EQ(batch->bytes()[0], std::byte{42});
            EXPECT_EQ(batch->cursor, (ReadCursor{17, 23}));
            batch.release();
            EXPECT_FALSE(queue.acquire_read());
        }


        TEST(BatchQueueTest, FullQueueWaitsForAcknowledgementEvenAcrossRetries)
        {
            BatchQueue queue(1, 8);
            auto first = queue.acquire_write();
            first.buffer()[0] = std::byte{19};
            const auto* address = first.buffer().data();
            ASSERT_TRUE(first.publish(4, {90, 0}, 1));

            std::promise<void> started;
            std::promise<bool> acquired;
            auto result = acquired.get_future();
            std::jthread producer([&](std::stop_token stop) {
                started.set_value();
                auto next = queue.acquire_write(stop);
                acquired.set_value(next && next.buffer().data() == address);
            });
            started.get_future().wait();
            {
                auto batch = queue.acquire_read();
                ASSERT_TRUE(batch);
                EXPECT_EQ(batch->ring_index, 4u);
                // Simulate a processing failure. Do not acknowledge it.
            }
            auto retry = queue.acquire_read();
            ASSERT_TRUE(retry);
            EXPECT_EQ(retry->cursor, (ReadCursor{90, 0}));
            EXPECT_EQ(retry->bytes()[0], std::byte{19});
            EXPECT_EQ(result.wait_for(50ms), std::future_status::timeout);
            retry.release();
            ASSERT_EQ(result.wait_for(5s), std::future_status::ready);
            EXPECT_TRUE(result.get());
        }


        TEST(BatchQueueTest, ClosingRejectsInFlightPublicationAndDrainsInOrder)
        {
            BatchQueue queue(3, 8);
            ASSERT_TRUE(queue.acquire_write().publish(1, {11, 1}, 1));
            ASSERT_TRUE(queue.acquire_write().publish(2, {15, 2}, 2));
            auto pending = queue.acquire_write();
            queue.close();
            queue.close();
            EXPECT_FALSE(pending.publish(3, {18, 3}, 3));
            EXPECT_FALSE(pending);
            EXPECT_FALSE(queue.acquire_write());
            for (std::size_t index : {1u, 2u}) {
                auto batch = queue.acquire_read();
                ASSERT_TRUE(batch);
                EXPECT_EQ(batch->ring_index, index);
                EXPECT_EQ(batch->bytes().size(), index);
                batch.release();
            }
            EXPECT_FALSE(queue.acquire_read());
        }


        TEST(BatchQueueTest, CloseAndStopTokensWakeBothKindsOfWaiters)
        {
            for (bool close : {false, true}) {
                for (bool full : {false, true}) {
                    SCOPED_TRACE(::testing::Message() << "close=" << close << ", full=" << full);
                    BatchQueue queue(1, 1);
                    if (full) {
                        ASSERT_TRUE(queue.acquire_write().publish(0, {1, 0}, 1));
                    }
                    std::promise<void> started;
                    std::promise<bool> acquired;
                    auto result = acquired.get_future();
                    std::jthread waiter([&](std::stop_token stop) {
                        started.set_value();
                        if (full)
                            acquired.set_value(static_cast<bool>(queue.acquire_write(stop)));
                        else
                            acquired.set_value(static_cast<bool>(queue.acquire_read(stop)));
                    });
                    started.get_future().wait();
                    EXPECT_EQ(result.wait_for(25ms), std::future_status::timeout);
                    if (close)
                        queue.close();
                    else
                        waiter.request_stop();
                    ASSERT_EQ(result.wait_for(5s), std::future_status::ready);
                    EXPECT_FALSE(result.get());
                    waiter.join();
                    if (full) {
                        auto remaining = queue.acquire_read();
                        ASSERT_TRUE(remaining);
                        EXPECT_EQ(remaining->cursor.counter, 1u);
                        remaining.release();
                    }
                    EXPECT_EQ(static_cast<bool>(queue.acquire_write()), !close);
                }
            }
        }


        TEST(BatchQueueTest, ConcurrentFifoWrapsAndReusesExactlyThreeBuffers)
        {
            constexpr std::uint64_t iterations = 20000;
            constexpr std::size_t capacity = 3;
            BatchQueue queue(capacity, sizeof(std::uint64_t));
            std::jthread producer([&](std::stop_token stop) {
                for (std::uint64_t i = 1; i <= iterations; ++i) {
                    auto slot = queue.acquire_write(stop);
                    if (!slot)
                        break;
                    write_at(slot.buffer(), 0, i);
                    if (!slot.publish(i % 7, {3 * i, 5 * i}, sizeof(i)))
                        break;
                }
                queue.close();
            });

            std::array<const std::byte*, capacity> addresses{};
            for (std::uint64_t i = 1; i <= iterations; ++i) {
                auto batch = queue.acquire_read();
                ASSERT_TRUE(batch);
                ASSERT_EQ(batch->ring_index, i % 7);
                ASSERT_EQ(batch->cursor, (ReadCursor{3 * i, 5 * i}));
                ASSERT_EQ(batch->bytes().size(), sizeof(i));
                ASSERT_EQ(read_at<std::uint64_t>(batch->bytes(), 0), i);
                auto& address = addresses[(i - 1) % capacity];
                if (!address)
                    address = batch->bytes().data();
                ASSERT_EQ(batch->bytes().data(), address);
                batch.release();
            }
            EXPECT_FALSE(queue.acquire_read());
            EXPECT_NE(addresses[0], addresses[1]);
            EXPECT_NE(addresses[1], addresses[2]);
            EXPECT_NE(addresses[2], addresses[0]);
        }

    } // namespace

} // namespace logweaver::impl::daemon
