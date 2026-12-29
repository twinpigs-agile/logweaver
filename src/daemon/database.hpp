// File: src/daemon/database.hpp
#pragma once

#include "../clockmetadata.hpp"
#include "../ringbuffer/ringsnapshot.hpp"

#include <memory>
#include <stdexcept>


namespace logweaver::impl::daemon {

    struct DaemonConfig;

    // Reopen the backend and reload committed checkpoints before retrying.
    class DatabaseError : public std::runtime_error {
    public:
        using std::runtime_error::runtime_error;
    };

    class Database {
    public:
        virtual ~Database() = default;

        // Return the last committed counter for this storage and ring, or zero.
        // Both operations report failures by throwing.
        [[nodiscard]]
        virtual counter_t checkpoint(Uuid storage_id, std::size_t ring) = 0;

        // Events may commit in multiple transactions. Publish the ring's
        // checkpoint only after every event is durable. Never regress it.
        // A failure can leave committed events, including an uncertain commit.
        // Retrying must be idempotent by (storage_id, record.counter()).
        // The validated snapshot and its bytes are borrowed only for this call.
        virtual void store(Uuid storage_id, std::size_t ring, const RingSnapshot& snapshot) = 0;
    };

    [[nodiscard]] std::unique_ptr<Database> open_database(const DaemonConfig& config);

} // namespace logweaver::impl::daemon
