// File: src/daemon/batchqueue.hpp
#pragma once

#include "../ringbuffer/ringbuffers.hpp"

#include <condition_variable>
#include <memory>
#include <mutex>
#include <stop_token>
#include <vector>


namespace logweaver::impl::daemon {

    class Batch {
    public:
        std::size_t ring_index{};
        ReadCursor cursor{};

        [[nodiscard]]
        Blob bytes() const noexcept { return {buffer_.get(), size_}; }

    private:
        friend class BatchQueue;

        void grow(std::size_t capacity);

        std::unique_ptr<std::byte[]> buffer_;
        std::size_t capacity_{};
        std::size_t size_{};
    };


    // One producer and one consumer, with at most one slot held by each.
    // Keep the queue alive until both have returned their slots and exited.
    // Neither filling nor processing a batch holds the queue mutex.
    class BatchQueue {
    public:
        BatchQueue(std::size_t capacity, std::size_t initial_bytes);

        class WriteSlot {
        public:
            WriteSlot(const WriteSlot&) = delete;
            WriteSlot& operator=(const WriteSlot&) = delete;
            ~WriteSlot() { cancel(); }

            explicit operator bool() const noexcept { return queue_ != nullptr; }

            [[nodiscard]]
            MutableBlob buffer() const noexcept;

            // Replace undersized scratch space without copying its contents.
            // Grow outside the storage lock, then obtain a new span and retry.
            void grow(std::size_t capacity);

            // Consumes this slot. Returns false if close() won the race.
            [[nodiscard]]
            bool publish(std::size_t ring_index, ReadCursor cursor, std::size_t bytes);
            void cancel() noexcept;

        private:
            friend class BatchQueue;
            explicit WriteSlot(BatchQueue* queue) noexcept : queue_(queue) {}
            BatchQueue* queue_;
        };

        class ReadSlot {
        public:
            ReadSlot(const ReadSlot&) = delete;
            ReadSlot& operator=(const ReadSlot&) = delete;
            ~ReadSlot();

            explicit operator bool() const noexcept { return queue_ != nullptr; }

            [[nodiscard]]
            const Batch* operator->() const noexcept;

            // Only release acknowledges processing. Dropping a slot without
            // release leaves the same batch at the front for a retry.
            void release() noexcept;

        private:
            friend class BatchQueue;
            explicit ReadSlot(BatchQueue* queue) noexcept : queue_(queue) {}
            BatchQueue* queue_;
        };

        // A stopped token cancels this acquisition only. Empty slots also
        // indicate a closed queue (after draining for the consumer).
        [[nodiscard]]
        WriteSlot acquire_write(std::stop_token stop = {});

        [[nodiscard]]
        ReadSlot acquire_read(std::stop_token stop = {});

        // Reject new publications, wake waiters and retain published batches.
        void close() noexcept;

    private:
        std::vector<Batch> slots_;
        std::mutex mutex_;
        std::condition_variable_any writable_;
        std::condition_variable_any readable_;
        std::size_t head_{};
        std::size_t tail_{};
        std::size_t published_{}; // Includes the batch currently being processed.
        bool writing_{};
        bool reading_{};
        bool closed_{};
    };

} // namespace logweaver::impl::daemon
