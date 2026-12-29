// File: src/daemon/sqlitedatabase.hpp
#pragma once

#include "database.hpp"

#include <filesystem>
#include <memory>


namespace logweaver::impl::daemon {

    struct SQLiteSettings {
        std::size_t max_open_databases{16}; // Daily files, excluding metadata.db.
        std::uint64_t max_idle_events{1000};
    };


    // Single collector, synchronous calls. The directory is created on demand.
    class SQLiteDatabase final : public Database {
    public:
        explicit SQLiteDatabase(const std::filesystem::path& directory, SQLiteSettings settings = {});
        ~SQLiteDatabase() override;

        [[nodiscard]]
        counter_t checkpoint(Uuid storage_id, std::size_t ring) override;

        void store(Uuid storage_id, std::size_t ring, const RingSnapshot& snapshot) override;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace logweaver::impl::daemon
