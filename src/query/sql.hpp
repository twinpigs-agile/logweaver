// File: src/query/sql.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "context.hpp"
#include "semantic.hpp"


namespace logweaver::impl::query {

    struct HistoricalPage {
        std::int64_t watermark;
        std::optional<std::int64_t> position{};
        Direction direction{Direction::ascending};
    };

    struct IncrementalPage {
        std::int64_t acknowledged;
        std::int64_t upper;
        std::optional<std::int64_t> continuation{};
    };

    struct DeliveryContext {
        std::variant<HistoricalPage, IncrementalPage> page;
        std::uint64_t limit;
    };

    struct GeneratedQuery {
        std::string sql;
        std::vector<Value> parameters; // Owned values. Slot 0 binds parameter 1.
        // Event slots with attachment size replacing content, then ingestion ID.
        bool operator==(const GeneratedQuery&) const = default;
    };

    enum class GenerationErrorCode {
        invalid_delivery, unsupported_operation, unrepresentable_parameter, unrepresentable_limit,
        backend_limit, inconsistent_input, unsupported_shape, invalid_offset, timestamp_out_of_range
    };

    struct GenerationError : std::runtime_error {
        GenerationErrorCode code;
        std::optional<Opcode> opcode;

        GenerationError(GenerationErrorCode code, const std::string& message, std::optional<Opcode> op = {})
            : std::runtime_error(message), code(code), opcode(op) {}
    };

    class SqlGenerator {
    public:
        virtual ~SqlGenerator() = default;

        [[nodiscard]] virtual GeneratedQuery generate(
            const AnalyzedProgram&, const QueryContext&, const DeliveryContext&) const = 0;
        [[nodiscard]] virtual GeneratedQuery generate(
            const AnalyzedSearch&, const QueryContext&, const DeliveryContext&) const = 0;
    };

} // namespace logweaver::impl::query
