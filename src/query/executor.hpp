// File: src/query/executor.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "sql.hpp"


namespace logweaver::impl::query {

    struct AttachmentInfo {
        std::string format;
        std::uint64_t size;
        bool operator==(const AttachmentInfo&) const = default;
    };

    struct RetrievedEvent {
        std::int64_t ingestion_id;
        Uuid storage_id;
        std::int64_t counter;
        std::uint32_t record_crc;
        std::int64_t ring;
        Timestamp received;
        Timestamp time_base;
        Duration monotonic;
        Timestamp time;
        std::string hostname;
        std::string process;
        std::int64_t pid;
        std::int64_t tid;
        Severity severity;
        std::string tag;
        std::string message;
        AttachmentInfo attachment;
        std::optional<std::int16_t> utc_offset_minutes{};
        bool operator==(const RetrievedEvent&) const = default;
    };

    struct AttachmentRequest {
        std::int64_t ingestion_id;
        std::uint64_t offset;
        std::uint64_t length;
    };

    struct AttachmentChunk {
        std::uint64_t total_size;
        std::uint64_t offset;
        Binary data;
        [[nodiscard]] bool has_more() const { return data.size() < total_size - offset; }
    };

    struct ChunkLimits {
        std::size_t max_events{1000};
        std::size_t max_bytes{1024 * 1024};
        std::size_t max_attachment_bytes{256 * 1024};
    };

    struct QueryOrigin {
        QueryContext clock;
        std::int64_t history;
        Parameters parameters{};
    };

    struct InitialRequest {
        std::uint64_t page_size;
        Direction direction{Direction::ascending};
        int utc_offset_minutes{};
        Parameters parameters{};
    };

    struct HistoryRequest {
        QueryOrigin origin;
        std::uint64_t page_size;
        std::optional<std::int64_t> position{};
        Direction direction{Direction::ascending};
    };

    struct IncrementRequest {
        QueryOrigin origin;
        std::uint64_t page_size;
        std::int64_t acknowledged;
    };

    // Resolved coordinates for retry, resume or the next logical page.
    struct Continuation {
        QueryOrigin origin;
        std::uint64_t page_size;
        std::uint64_t remaining;
        std::variant<HistoricalPage, IncrementalPage> page;
    };

    using QueryRequest = std::variant<InitialRequest, HistoryRequest, IncrementRequest, Continuation>;
    enum class PageStatus { more_in_page, more_pages, exhausted };

    struct QueryChunk {
        Continuation start;
        std::vector<RetrievedEvent> events{};
        std::size_t bytes{};
        PageStatus status{PageStatus::exhausted};
        std::optional<Continuation> next{};

        [[nodiscard]] std::optional<std::int64_t> first_id() const
        {
            if (events.empty())
                return {};
            return events.front().ingestion_id;
        }

        [[nodiscard]] std::optional<std::int64_t> last_id() const
        {
            if (events.empty())
                return {};
            return events.back().ingestion_id;
        }

        // A proposal only. The caller accepts this after processing the chunk.
        [[nodiscard]] std::optional<std::int64_t> completed_through() const
        {
            if (const auto* page = std::get_if<IncrementalPage>(&start.page);
                page && status == PageStatus::exhausted)
                return page->upper;
            return {};
        }
    };

    enum class ExecutionErrorCode {
        invalid_request, invalid_continuation, invalid_limits, invalid_range, not_found,
        unavailable, incompatible_schema, contention, generation, preparation, binding,
        evaluation, representation, resource, transaction
    };

    struct ExecutionError : std::runtime_error {
        ExecutionErrorCode code;
        std::optional<GenerationErrorCode> generation_code;
        SourceSpan span{};
        ExecutionError(ExecutionErrorCode code, const std::string& message,
                       std::optional<GenerationErrorCode> cause = {}, SourceSpan span = {})
            : std::runtime_error(message), code(code), generation_code(cause), span(span) {}
    };

    class QueryExecutor {
    public:
        virtual ~QueryExecutor() = default;
        [[nodiscard]] virtual QueryChunk execute(const AnalyzedProgram&, const QueryRequest&) = 0;
        [[nodiscard]] virtual QueryChunk execute(const AnalyzedSearch&, const QueryRequest&) = 0;
        [[nodiscard]] virtual RetrievedEvent get_event(std::int64_t ingestion_id) = 0;
        [[nodiscard]] virtual AttachmentChunk read_attachment(const AttachmentRequest&) = 0;
    };

} // namespace logweaver::impl::query
