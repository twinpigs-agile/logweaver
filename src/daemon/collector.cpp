// File: src/daemon/collector.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "collector.hpp"

#include <algorithm>
#include <cstdio>


namespace logweaver::impl::daemon {

    namespace {
        struct CounterText {
            char value[24]{"invalid"};

            explicit CounterText(std::optional<counter_t> counter) noexcept
            {
                if (counter)
                    std::snprintf(value, sizeof value, "%llu", static_cast<unsigned long long>(*counter));
            }
        };
    } // namespace

    Collector::Collector(Storage& storage, Database& database, Destination destination)
        : storage_{storage, destination}, database_(database)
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
        } catch (ConsistencyError& error) {
            stop(error);
            throw;
        }
    }


    counter_t Collector::reconcile(counter_t checkpoint)
    {
        // The durable floor survives expiration of the entire event history.
        const auto persisted = database_.maximum_counter(storage_id_);
        const auto global = storage_.lock()->counter();
        if (!global || *global < persisted) {
            storage_.verify(persisted);
            const auto restored = storage_.lock()->counter();
            char message[256];
            std::snprintf(message, sizeof message,
                          "counter rollback: global=%s checkpoint=%llu persisted=%llu restored=%llu",
                          CounterText(global).value,
                          static_cast<unsigned long long>(checkpoint), static_cast<unsigned long long>(persisted),
                          static_cast<unsigned long long>(restored.value_or(0)));
            storage_.report(message);
        }
        if (checkpoint > persisted)
            throw ConsistencyError("checkpoint=" + std::to_string(checkpoint) +
                                   " exceeds maximum persisted counter=" + std::to_string(persisted));
        return persisted;
    }


    void Collector::restore()
    {
        counter_t highest{};
        for (auto& ring : rings_) {
            const auto saved = database_.checkpoint(storage_id_, ring.index);
            ring.cursor = {saved.counter, invalid_offset};
            restored_.add(ring.index, saved);
            highest = std::max(highest, saved.counter);
        }

        const auto persisted = reconcile(highest);
        if (!persisted)
            return;

        // A contradiction within the database has no safe winner.
        for (const auto& ring : rings_) {
            const auto counter = ring.cursor.counter;
            if (counter) {
                const auto crc = database_.event_crc(storage_id_, counter);
                const auto expected = restored_.find(counter);
                if (crc && expected && *crc != *expected)
                    throw ConsistencyError("checkpoint CRC mismatch", ring.index, counter, *expected, *crc);
            }
        }

        for (auto& ring : rings_) {
            // A matching tail cannot rule out an earlier counter reuse,
            // even when a previous connection already restored the floor.
            StoreResult conflicts;
            for (const auto record : snapshot(ring, {})) {
                const auto counter = record.counter();
                if (counter > persisted)
                    break;
                auto crc = restored_.find(counter);
                if (!crc)
                    crc = database_.event_crc(storage_id_, counter);
                if (crc) {
                    conflicts.compare(record, *crc);
                    if (counter > ring.cursor.counter)
                        ring.reported.compare(record, *crc);
                }
            }
            if (conflicts.collisions)
                report(ring.index, conflicts, true);
        }
    }


    void Collector::report(std::size_t ring, const StoreResult& conflicts, bool startup) noexcept
    {
        char message[384];
        std::snprintf(message, sizeof message,
            "event identity collision: phase=%s storage=%016llx%016llx ring=%zu counter=%llu "
            "persisted_crc=%u incoming_crc=%u collisions=%zu %s; collection continues",
            startup ? "reconciliation" : "store",
            static_cast<unsigned long long>(storage_id_.high), static_cast<unsigned long long>(storage_id_.low),
            ring, static_cast<unsigned long long>(conflicts.first_counter),
            static_cast<unsigned>(conflicts.persisted_crc), static_cast<unsigned>(conflicts.incoming_crc),
            conflicts.collisions, startup ? "persisted history retained" : "incoming event discarded");
        storage_.report(message);
    }


    void Collector::stop(ConsistencyError& error)
    {
        stopped_ = true;
        try {
            const auto maximum = database_.maximum_counter(storage_id_);
            const auto previous = storage_.lock()->counter();
            storage_.verify(maximum);
            const auto restored = storage_.lock()->counter();
            const Message message("synchronization stopped: %s persisted=%llu counter=%s->%llu",
                                  error.what(), static_cast<unsigned long long>(maximum),
                                  CounterText(previous).value,
                                  static_cast<unsigned long long>(restored.value_or(0)));
            storage_.report(message.text, true);
            error.reported = true;
        } catch (const std::exception& failure) {
            // Keep the original consistency error even if reconciliation
            // failed. All database and storage scopes have unwound.
            const Message message("synchronization stopped: %s; reconciliation failed: %s",
                                  error.what(), failure.what());
            storage_.destination.write(Level::error, message.text);
            error.reported = true;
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
                const auto result = database_.store(storage_id_, ring.index, records, restored_);
                ring.cursor = records.cursor();
                if (result.collisions && result != ring.reported) {
                    // Unexpected durable history may also raise the floor.
                    reconcile(ring.cursor.counter);
                    report(ring.index, result, false);
                }
                ring.reported = {};
            }
            restored_ = {};
        } catch (ConsistencyError& error) {
            stop(error);
            throw;
        }
    }

} // namespace logweaver::impl::daemon
