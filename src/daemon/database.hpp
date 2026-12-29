// File: src/daemon/database.hpp
#pragma once

#include "../clockmetadata.hpp"
#include "../ringbuffer/ringsnapshot.hpp"


namespace logweaver::impl::daemon {

    class Database {
    public:
        virtual ~Database() = default;

        // Return the last committed counter for this storage and ring, or zero.
        // Both operations report failures by throwing.
        [[nodiscard]]
        virtual counter_t checkpoint(Uuid storage_id, std::size_t ring) = 0;

        // Commit all unread records and snapshot.cursor().counter in one
        // transaction. Retries after an uncertain commit must be idempotent
        // by (storage_id, record.counter()). Never regress the checkpoint.
        // The validated snapshot and its bytes are borrowed only for this call.
        virtual void store(Uuid storage_id, std::size_t ring, const RingSnapshot& snapshot) = 0;
    };

} // namespace logweaver::impl::daemon
