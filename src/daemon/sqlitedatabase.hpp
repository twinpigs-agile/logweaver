// File: src/daemon/sqlitedatabase.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "database.hpp"

#include <filesystem>
#include <memory>


namespace logweaver::impl::daemon {

    struct SQLiteSettings {
        std::size_t max_open_databases{16}; // Partition files, excluding metadata.db.
        std::uint64_t max_idle_events{1000};
    };


    // Single collector, synchronous calls. The directory is created on demand.
    class SQLiteDatabase final : public Database {
    public:
        explicit SQLiteDatabase(const std::filesystem::path& directory, SQLiteSettings settings = {});
        ~SQLiteDatabase() override;

        [[nodiscard]]
        Checkpoint checkpoint(Uuid storage_id, std::size_t ring) override;
        [[nodiscard]] counter_t maximum_counter(Uuid storage_id) override;
        [[nodiscard]] std::optional<std::uint32_t> event_crc(Uuid storage_id, counter_t counter) override;

        // Exceptional maintenance after an out-of-band restore of partition files.
        void rebuild_catalog();

        void store(Uuid storage_id, std::size_t ring, const RingSnapshot& snapshot) override;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace logweaver::impl::daemon
