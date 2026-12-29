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

        // Include durable events whose checkpoint publication failed.
        [[nodiscard]] virtual counter_t maximum_counter(Uuid storage_id) = 0;

        // Reconcile a suspected rollback or partial commit. Report conflicting
        // persisted copies of the same identity as a ConsistencyError.
        [[nodiscard]] virtual std::optional<std::uint32_t> event_crc(Uuid storage_id, counter_t counter) = 0;

        // Events may commit in multiple transactions. Publish the ring's
        // checkpoint only after every event is durable. Never regress it.
        // A failure can leave committed events, including an uncertain commit.
        // An unchanged retry is idempotent. Compare original CRCs on key
        // conflicts. A partitioned backend may enforce uniqueness locally.
        // Throw ConsistencyError on detected collisions and DatabaseError on outages.
        // The validated snapshot and its bytes are borrowed only for this call.
        virtual void store(Uuid storage_id, std::size_t ring, const RingSnapshot& snapshot) = 0;
    };

    [[nodiscard]] std::unique_ptr<Database> open_database(const DaemonConfig& config);

} // namespace logweaver::impl::daemon
