// File: src/daemon/collector.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "database.hpp"
#include "diagnostics.hpp"

#include <memory>
#include <vector>


namespace logweaver::impl::daemon {

    // Single-threaded. Storage and Database must outlive the collector.
    class Collector {
    public:
        Collector(Storage& storage, Database& database, Destination destination = {});

        // Visit each ring once in ascending capacity order. Database exceptions
        // stop the pass. Previously committed rings keep their progress.
        void collect_once();

    private:
        struct Ring {
            std::size_t index{};
            std::size_t capacity{};
            ReadCursor cursor{};
            StoreResult reported{};
        };

        SnapshotResult acquire(const Ring& ring, ReadCursor committed);
        RingSnapshot snapshot(const Ring& ring, ReadCursor committed);
        void restore();
        counter_t reconcile(counter_t checkpoint);
        void report(std::size_t ring, const StoreResult& conflicts, bool startup) noexcept;
        void stop(ConsistencyError& error);

        DiagnosticStorage storage_;
        Database& database_;
        Uuid storage_id_{};
        std::vector<Ring> rings_;
        CheckpointCrcs restored_;
        std::unique_ptr<std::byte[]> buffer_;
        bool stopped_{};
    };

} // namespace logweaver::impl::daemon
