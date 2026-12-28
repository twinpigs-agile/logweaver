// File: src/daemon/batchqueue.cpp
#include "batchqueue.hpp"

#include <stdexcept>
#include <utility>


namespace logweaver::impl::daemon {

    void Batch::grow(std::size_t capacity)
    {
        if (capacity > capacity_) {
            buffer_ = std::make_unique_for_overwrite<std::byte[]>(capacity);
            capacity_ = capacity;
        }
    }


    BatchQueue::BatchQueue(std::size_t capacity, std::size_t initial_bytes)
        : slots_(capacity)
    {
        if (!capacity)
            throw std::invalid_argument("Batch queue capacity must be positive");
        for (auto& batch : slots_)
            batch.grow(initial_bytes);
    }


    BatchQueue::WriteSlot BatchQueue::acquire_write(std::stop_token stop)
    {
        std::unique_lock lock(mutex_);
        if (writing_)
            throw std::logic_error("Producer already holds a batch");
        writable_.wait(lock, stop, [&] { return closed_ || published_ < slots_.size(); });
        if (closed_ || stop.stop_requested())
            return WriteSlot{nullptr};

        writing_ = true;
        return WriteSlot{this};
    }


    MutableBlob BatchQueue::WriteSlot::buffer() const noexcept
    {
        if (!queue_)
            return {};
        const auto& batch = queue_->slots_[queue_->tail_];
        return {batch.buffer_.get(), batch.capacity_};
    }


    void BatchQueue::WriteSlot::grow(std::size_t capacity)
    {
        if (!queue_)
            throw std::logic_error("No producer slot");
        queue_->slots_[queue_->tail_].grow(capacity);
    }


    bool BatchQueue::WriteSlot::publish(std::size_t ring_index, ReadCursor cursor, std::size_t bytes)
    {
        if (!queue_)
            throw std::logic_error("No producer slot");
        auto& queue = *queue_;
        auto& batch = queue.slots_[queue.tail_];
        if (bytes > batch.capacity_)
            throw std::out_of_range("Batch exceeds slot capacity");

        batch.ring_index = ring_index;
        batch.cursor = cursor;
        batch.size_ = bytes;
        {
            std::lock_guard lock(queue.mutex_);
            queue_ = nullptr;
            queue.writing_ = false;
            if (queue.closed_)
                return false;
            queue.tail_ = (queue.tail_ + 1) % queue.slots_.size();
            ++queue.published_;
        }
        queue.readable_.notify_one();
        return true;
    }


    void BatchQueue::WriteSlot::cancel() noexcept
    {
        if (auto* queue = std::exchange(queue_, nullptr)) {
            std::lock_guard lock(queue->mutex_);
            queue->writing_ = false;
        }
    }


    BatchQueue::ReadSlot BatchQueue::acquire_read(std::stop_token stop)
    {
        std::unique_lock lock(mutex_);
        if (reading_)
            throw std::logic_error("Consumer already holds a batch");
        readable_.wait(lock, stop, [&] { return closed_ || published_ != 0; });
        if (!published_ || stop.stop_requested())
            return ReadSlot{nullptr};

        reading_ = true;
        return ReadSlot{this};
    }


    const Batch* BatchQueue::ReadSlot::operator->() const noexcept
    {
        return queue_ ? &queue_->slots_[queue_->head_] : nullptr;
    }


    BatchQueue::ReadSlot::~ReadSlot()
    {
        if (queue_) {
            std::lock_guard lock(queue_->mutex_);
            queue_->reading_ = false;
        }
    }


    void BatchQueue::ReadSlot::release() noexcept
    {
        auto* queue = std::exchange(queue_, nullptr);
        if (!queue)
            return;
        {
            std::lock_guard lock(queue->mutex_);
            queue->reading_ = false;
            queue->head_ = (queue->head_ + 1) % queue->slots_.size();
            --queue->published_;
        }
        queue->writable_.notify_one();
    }


    void BatchQueue::close() noexcept
    {
        {
            std::lock_guard lock(mutex_);
            closed_ = true;
        }
        writable_.notify_all();
        readable_.notify_all();
    }

} // namespace logweaver::impl::daemon
