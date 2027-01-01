// File: src/daemon/database.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "../databasestate.hpp"
#include "../ringbuffer/ringsnapshot.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>


namespace logweaver::impl::daemon {

    struct DaemonConfig;
    using ingestion_id_t = std::int64_t;

    struct Checkpoint {
        counter_t counter{};
        std::uint32_t record_crc{};

        bool operator==(const Checkpoint&) const = default;
    };

    // Incoming conflicts are ordinary outcomes. Inconsistent durable
    // evidence, on the other hand, cannot be resolved by retrying.
    class ConsistencyError : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;

        // The application must not repeat the collector's operator notice.
        bool reported{};

        ConsistencyError(const char* reason, std::size_t ring, counter_t counter,
                         std::uint32_t expected, std::uint32_t actual)
            : std::runtime_error(std::string(reason) + " ring=" + std::to_string(ring) +
                                 " counter=" + std::to_string(counter) +
                                 " expected_crc=" + std::to_string(expected) +
                                 " actual_crc=" + std::to_string(actual))
        {}
    };

    // Exact evidence for one storage UUID, including expired rows.
    class CheckpointCrcs {
    public:
        void add(std::size_t ring, Checkpoint saved)
        {
            if (!saved.counter)
                return;
            const auto [it, inserted] = values_.emplace(saved.counter, saved.record_crc);
            if (!inserted && it->second != saved.record_crc)
                throw ConsistencyError("contradictory checkpoints", ring, saved.counter,
                                       it->second, saved.record_crc);
        }

        [[nodiscard]] std::optional<std::uint32_t> find(counter_t counter) const
        {
            const auto it = values_.find(counter);
            if (it == values_.end())
                return std::nullopt;
            return it->second;
        }

    private:
        std::map<counter_t, std::uint32_t> values_;
    };

    struct StoreResult {
        std::size_t collisions{};
        counter_t first_counter{};
        std::uint32_t persisted_crc{};
        std::uint32_t incoming_crc{};

        void compare(const Record& record, std::uint32_t persisted)
        {
            if (persisted == record.crc())
                return;
            if (++collisions == 1) {
                first_counter = record.counter();
                persisted_crc = persisted;
                incoming_crc = record.crc();
            }
        }

        bool operator==(const StoreResult&) const = default;
    };

    // Reopen the backend and reload committed checkpoints before retrying.
    class DatabaseError : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    class Database {
    public:
        virtual ~Database() = default;

        // Database-wide insertion watermark, independent of surviving rows.
        [[nodiscard]] virtual DatabaseState database_state() = 0;
        [[nodiscard]] ingestion_id_t last_ingestion_id() { return database_state().last_ingestion_id; }

        // Return the last committed counter and original CRC, or {}.
        [[nodiscard]]
        virtual Checkpoint checkpoint(Uuid storage_id, std::size_t ring) = 0;

        // The durable counter floor includes expired events.
        [[nodiscard]] virtual counter_t maximum_counter(Uuid storage_id) = 0;

        // Only surviving events have a row. Checkpoints outlive retention.
        [[nodiscard]] virtual std::optional<std::uint32_t> event_crc(Uuid storage_id, counter_t counter) = 0;

        // Commit a borrowed, validated snapshot and its checkpoint atomically.
        // Count discarded conflicts only on commit. Advance through them
        // using the durable CRC. Never regress or resurrect a committed row.
        // Retain exact checkpoint evidence from this UUID's reconciliation
        // until every ring has had a chance to process its live history.
        virtual StoreResult store(Uuid storage_id, std::size_t ring, const RingSnapshot& snapshot,
                                  const CheckpointCrcs& restored = {}) = 0;

        // Perform one bounded unit of work after a successful pass.
        // Return true if another unit may be useful now.
        virtual bool maintain() = 0;
    };

    [[nodiscard]] std::unique_ptr<Database> open_database(const DaemonConfig& config);

} // namespace logweaver::impl::daemon
