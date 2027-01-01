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
        Uuid database_id_; // Immutable for this validated connection.
    };

} // namespace logweaver::impl::query
