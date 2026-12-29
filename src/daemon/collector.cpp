// File: src/daemon/collector.cpp
#include "collector.hpp"

#include <algorithm>


namespace logweaver::impl::daemon {

    Collector::Collector(Storage& storage, Database& database)
        : storage_(storage), database_(database)
    {
        // Storage keeps its identity and partition for the mapping's lifetime.
        // Allocate both the ring descriptors and the copy buffer outside the lock.
        std::size_t count{};
        {
            auto access = storage_.lock();
            const auto metadata = access->metadata();
            const auto size = access->size();
            if (!metadata || !size || !*size) {
                access.require_recovery();
                throw StorageError(metadata ? RingError::invalid_configuration : RingError::metadata_lost);
            }
            storage_id_ = metadata->storage_uuid;
            count = *size;
        }

        rings_.resize(count);
        {
            auto access = storage_.lock();
            for (std::size_t i = 0; i < count; ++i) {
                const auto reader = access->buffer(i);
                if (!reader) {
                    access.require_recovery();
                    throw StorageError(RingError::invalid_configuration);
                }
                rings_[i] = {i, reader->capacity()};
            }
        }

        std::ranges::sort(rings_, [](const Ring& a, const Ring& b) {
            return a.capacity == b.capacity ? a.index < b.index : a.capacity < b.capacity;
        });
        buffer_ = std::make_unique_for_overwrite<std::byte[]>(rings_.back().capacity);
        for (auto& ring : rings_)
            ring.cursor = {database_.checkpoint(storage_id_, ring.index), invalid_offset};
    }


    SnapshotResult Collector::acquire(const Ring& ring, ReadCursor committed)
    {
        auto access = storage_.lock();
        const auto reader = access->buffer(ring.index);
        if (!reader || reader->capacity() != ring.capacity) {
            access.require_recovery();
            return {.error = RingError::invalid_configuration};
        }

        auto result = reader->snapshot_after(committed, {buffer_.get(), ring.capacity});
        if (!result)
            access.require_recovery();
        return result;
    }


    void Collector::collect_once()
    {
        for (auto& ring : rings_) {
            auto result = acquire(ring, ring.cursor);
            if (!result)
                continue;

            auto error = result.snapshot.validate();
            if (error == RingError::full_snapshot_required) {
                result = acquire(ring, {ring.cursor.counter, invalid_offset});
                if (!result)
                    continue;
                error = result.snapshot.validate();
            }

            if (error != RingError::none) {
                // Validation ran after unlocking. A recovery on reacquisition
                // already checked the live storage. Otherwise request one now.
                auto access = storage_.lock();
                if (!access.was_abandoned())
                    access.require_recovery();
                continue;
            }

            if (result.snapshot.empty())
                continue;

            database_.store(storage_id_, ring.index, result.snapshot);
            ring.cursor = result.snapshot.cursor();
        }
    }

} // namespace logweaver::impl::daemon
