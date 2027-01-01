// File: src/query/sqliteexecutor.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "executor.hpp"

#include <filesystem>
#include <functional>

struct sqlite3;


namespace logweaver::impl::query {

    // One synchronous caller at a time. A separate reader per instance.
    class SQLiteQueryExecutor final : public QueryExecutor {
    public:
        using Clock = std::function<Timestamp()>;

        explicit SQLiteQueryExecutor(const std::filesystem::path& file, ChunkLimits limits = {}, Clock clock = {});
        ~SQLiteQueryExecutor() override;

        // Installed and removed on the owning thread, once per cancellable operation.
        using CancelCheck = bool (*)(void*) noexcept;
        void cancellation(CancelCheck check = nullptr, void* context = nullptr) noexcept;
        [[nodiscard]] bool idle() const noexcept;
        [[nodiscard]] EventBatch bounded_events(std::span<const IngestionId> ids, std::size_t single_bytes);

        [[nodiscard]] DatabaseState database_state() override;

        [[nodiscard]] QueryChunk execute(const AnalyzedProgram&, const QueryRequest&) override;
        [[nodiscard]] QueryChunk execute(const AnalyzedSearch&, const QueryRequest&) override;
        [[nodiscard]] EventBatch get_events(std::span<const IngestionId> ids) override;
        [[nodiscard]] AttachmentChunk read_attachment(const AttachmentRequest&) override;

    private:
        friend struct SQLiteReaderTestAccess;
        std::unique_ptr<sqlite3, int(*)(sqlite3*)> db_;
        ChunkLimits limits_;
        Clock clock_;
        CancelCheck cancelled_{};
        void* cancellation_context_{};
        Uuid database_id_; // Immutable for this validated connection.
    };

} // namespace logweaver::impl::query
