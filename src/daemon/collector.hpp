// File: src/daemon/collector.hpp
#pragma once

#include "database.hpp"
#include "../storage/storage.hpp"

#include <memory>
#include <vector>


namespace logweaver::impl::daemon {

    // Single-threaded. Storage and Database must outlive the collector.
    class Collector {
    public:
        Collector(Storage& storage, Database& database);

        // Visit each ring once in ascending capacity order. Database exceptions
        // stop the pass. Previously committed rings keep their progress.
        void collect_once();

    private:
        struct Ring {
            std::size_t index{};
            std::size_t capacity{};
            ReadCursor cursor{};
        };

        SnapshotResult acquire(const Ring& ring, ReadCursor committed);

        Storage& storage_;
        Database& database_;
        Uuid storage_id_{};
        std::vector<Ring> rings_;
        std::unique_ptr<std::byte[]> buffer_;
    };

} // namespace logweaver::impl::daemon
