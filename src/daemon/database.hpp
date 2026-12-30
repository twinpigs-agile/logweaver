// File: src/daemon/database.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "../clockmetadata.hpp"
#include "../ringbuffer/ringsnapshot.hpp"

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>


namespace logweaver::impl::daemon {

    struct DaemonConfig;

    struct Checkpoint {
        counter_t counter{};
        std::uint32_t record_crc{};

        bool operator==(const Checkpoint&) const = default;
    };

    // Retrying unchanged input cannot resolve a conflicting identity.
    class ConsistencyError : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;

        ConsistencyError(const char* reason, std::size_t ring, counter_t counter,
                         std::uint32_t expected, std::uint32_t actual)
            : std::runtime_error(std::string(reason) + " ring=" + std::to_string(ring) +
                                 " counter=" + std::to_string(counter) +
                                 " expected_crc=" + std::to_string(expected) +
                                 " actual_crc=" + std::to_string(actual))
        {}
    };

    // Reopen the backend and reload committed checkpoints before retrying.
    class DatabaseError : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    class Database {
    public:
        virtual ~Database() = default;

        // Return the last committed counter and original CRC, or {}.
        [[nodiscard]]
        virtual Checkpoint checkpoint(Uuid storage_id, std::size_t ring) = 0;

        // The durable counter floor includes expired events.
        [[nodiscard]] virtual counter_t maximum_counter(Uuid storage_id) = 0;

        // Only surviving events have a row. Checkpoints outlive retention.
        [[nodiscard]] virtual std::optional<std::uint32_t> event_crc(Uuid storage_id, counter_t counter) = 0;

        // Commit a borrowed, validated snapshot and its checkpoint atomically.
        // Never regress a checkpoint or reinsert rows at or below it.
        // Throw ConsistencyError on detected collisions and DatabaseError on outages.
        virtual void store(Uuid storage_id, std::size_t ring, const RingSnapshot& snapshot) = 0;

        // Perform one bounded unit of work after a successful pass.
        // Return true if another unit may be useful now.
        virtual bool maintain() = 0;
    };

    [[nodiscard]] std::unique_ptr<Database> open_database(const DaemonConfig& config);

} // namespace logweaver::impl::daemon
