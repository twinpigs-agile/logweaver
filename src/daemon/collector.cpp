// File: src/daemon/collector.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "collector.hpp"

#include <algorithm>


namespace logweaver::impl::daemon {

    Collector::Collector(Storage& storage, Database& database)
        : storage_(storage), database_(database)
    {
        // Storage keeps its identity and partition for the mapping's lifetime.
        // Allocate both the ring descriptors and the copy buffer outside the lock.
        const auto configure = [&] {
            std::size_t count{};
            {
                auto access = storage_.lock();
                const auto metadata = access->metadata();
                const auto size = access->size();
                if (!metadata || !size || !*size) {
                    access.require_recovery();
                    return false;
                }
                storage_id_ = metadata->storage_uuid;
                count = *size;
            }
            rings_.resize(count);
            auto access = storage_.lock();
            for (std::size_t i = 0; i < count; ++i) {
                const auto reader = access->buffer(i);
                if (!reader) {
                    access.require_recovery();
                    return false;
                }
                rings_[i] = {i, reader->capacity()};
            }
            return true;
        };
        if (!configure()) {
            storage_.verify();
            if (!configure())
                throw StorageError(RingError::invalid_configuration);
        }

        std::ranges::sort(rings_, [](const Ring& a, const Ring& b) {
            return a.capacity == b.capacity ? a.index < b.index : a.capacity < b.capacity;
        });
        buffer_ = std::make_unique_for_overwrite<std::byte[]>(rings_.back().capacity);
        try {
            restore();
        } catch (const ConsistencyError& error) {
            stop(error);
            throw;
        }
    }


    void Collector::restore()
    {
        counter_t highest{};
        for (auto& ring : rings_) {
            const auto saved = database_.checkpoint(storage_id_, ring.index);
            ring.cursor = {saved.counter, invalid_offset};
            ring.checkpoint_crc = saved.record_crc;
            highest = std::max(highest, saved.counter);
        }

        // Events may have committed without any checkpoint at all.
        const auto persisted = database_.maximum_counter(storage_id_);
        const auto global = storage_.lock()->counter();
        const bool rollback = !global || *global < persisted;
        if (rollback) {
            storage_.verify(persisted);
            auto access = storage_.lock();
            Storage::report(*access, "counter rollback: global=" +
                (global ? std::to_string(*global) : "invalid") + " checkpoint=" + std::to_string(highest) +
                " persisted=" + std::to_string(persisted) + " restored=" + std::to_string(access->counter().value()));
        }
        if (highest > persisted)
            throw ConsistencyError("checkpoint=" + std::to_string(highest) +
                                   " exceeds maximum persisted counter=" + std::to_string(persisted));

        for (const auto& ring : rings_) {
            const auto committed = ring.cursor.counter;
            if (!persisted)
                continue;
            // Validate our own copy. This also checks a checkpoint at the
            // tail, where snapshot_after(committed) would copy nothing.
            const auto live = snapshot(ring, {});
            for (const auto record : live.newest_first()) {
                const auto counter = record.counter();
                if (counter == committed && record.crc() != ring.checkpoint_crc)
                    throw ConsistencyError("checkpoint CRC mismatch", ring.index, counter,
                                           ring.checkpoint_crc, record.crc());
                if (!rollback && counter == committed)
                    break;
                // Check a possible partial commit even if the global counter
                // has already been restored. A retry could route a conflicting
                // event to a different file. Also check older live history
                // when the checkpoint itself is missing or storage rolled back.
                if (counter > persisted)
                    continue;
                const auto crc = database_.event_crc(storage_id_, counter);
                if (crc && *crc != record.crc())
                    throw ConsistencyError("event identity collision", ring.index, counter, *crc, record.crc());
                if (!crc && counter <= committed)
                    throw ConsistencyError("unpersisted live event ring=" + std::to_string(ring.index) +
                        " counter=" + std::to_string(counter) + " below checkpoint=" + std::to_string(committed));
            }
        }
    }


    void Collector::stop(const ConsistencyError& error)
    {
        stopped_ = true;
        try {
            const auto maximum = database_.maximum_counter(storage_id_);
            const auto previous = storage_.lock()->counter();
            storage_.verify(maximum);
            auto access = storage_.lock();
            Storage::report(*access, std::string("synchronization stopped: ") + error.what() +
                " persisted=" + std::to_string(maximum) +
                " counter=" + (previous ? std::to_string(*previous) : "invalid") +
                "->" + std::to_string(access->counter().value()));
        } catch (const std::exception& failure) {
            throw ConsistencyError(std::string(error.what()) + "; reconciliation failed: " + failure.what());
        }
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


    RingSnapshot Collector::snapshot(const Ring& ring, ReadCursor committed)
    {
        for (int attempt = 0; ; ++attempt) {
            auto result = acquire(ring, committed);
            auto error = result ? result.snapshot.validate() : result.error;
            if (error == RingError::full_snapshot_required) {
                committed.offset = invalid_offset;
                result = acquire(ring, committed);
                error = result ? result.snapshot.validate() : result.error;
            }
            if (error == RingError::none)
                return result.snapshot;

            // A writer may have replaced the damaged record while unlocked.
            storage_.verify();
            if (attempt)
                throw StorageError(error);
            committed.offset = invalid_offset;
        }
    }


    void Collector::collect_once()
    {
        if (stopped_)
            throw ConsistencyError("synchronization stopped after a consistency failure");
        try {
            for (auto& ring : rings_) {
                const auto records = snapshot(ring, ring.cursor);
                if (records.empty())
                    continue;
                database_.store(storage_id_, ring.index, records);
                ring.cursor = records.cursor();
            }
        } catch (const ConsistencyError& error) {
            stop(error);
            throw;
        }
    }

} // namespace logweaver::impl::daemon
