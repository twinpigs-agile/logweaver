// File: src/daemon/sqlitedatabase.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "database.hpp"

#include <filesystem>
#include <memory>


namespace logweaver::impl::daemon {

    struct SQLiteSettings {
        std::uint64_t retention_days{};
        // Optional synchronous notification after a watermark commit.
        void* context{};
        void (*committed)(void*, std::int64_t) noexcept = nullptr;
    };


    // Single collector, synchronous calls. The directory is created on demand.
    class SQLiteDatabase final : public Database {
    public:
        explicit SQLiteDatabase(const std::filesystem::path& directory, SQLiteSettings settings = {});
        ~SQLiteDatabase() override;

        [[nodiscard]] DatabaseState database_state() override;
        [[nodiscard]]
        Checkpoint checkpoint(Uuid storage_id, std::size_t ring) override;
        [[nodiscard]] counter_t maximum_counter(Uuid storage_id) override;
        [[nodiscard]] std::optional<std::uint32_t> event_crc(Uuid storage_id, counter_t counter) override;
        StoreResult store(Uuid storage_id, std::size_t ring, const RingSnapshot& snapshot,
                          const CheckpointCrcs& restored = {}) override;
        bool maintain() override;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace logweaver::impl::daemon
