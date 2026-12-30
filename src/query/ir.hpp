// File: src/query/ir.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "../clockmetadata.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>


namespace logweaver::impl::query {

    using Binary = std::vector<std::byte>;
    // NULL is nullptr. Timestamps and durations use signed integer nanoseconds.
    using Value = std::variant<std::nullptr_t, bool, std::int64_t, double, std::string, Uuid, Binary>;

    enum class ResultType { scalar, event, value_collection, event_collection };

    enum class Field {
        storage_id, counter, record_crc, ring, received_ns,
        time_base, monotonic_ns, utc_ns, hostname, process, pid, tid,
        severity, tag, message, format, blob
    };

    enum class Opcode {
        add, subtract, multiply, divide, modulo, negate,
        equal, not_equal, less, less_equal, greater, greater_equal,
        logical_and, logical_or, logical_not,
        is_null, is_not_null, in, not_in,
        contains, starts_with, ends_with, like, concat, substring, length, lower, upper, trim,
        abs, round, floor, ceil, sqrt, power,
        count, sum, min, max, avg,
        first, last, single
    };

    struct Variable {
        std::string name; // Without the leading '$'.
    };

    struct Query;
    struct Operation;
    struct FieldAccess;

    // A bare Field refers to the current event. Copies share immutable
    // subqueries and field sources. Operations own their operands by value.
    using Subquery = std::shared_ptr<const Query>;
    using Expression = std::variant<Value, Field, Variable, Operation, Subquery, FieldAccess>;

    struct Operation {
        Opcode opcode;
        std::vector<Expression> operands;
    };

    struct FieldAccess {
        std::shared_ptr<const Expression> source;
        Field field;
    };

    struct Projection {
        Expression expression;
        std::optional<std::string> alias;
    };

    enum class Direction { ascending, descending };

    struct Ordering {
        Expression expression;
        Direction direction{Direction::ascending};
    };

    struct Query {
        std::optional<Expression> from; // Omitted selects the default event collection.
        std::vector<Projection> select; // Empty selects all event fields.
        std::optional<Expression> where;
        std::vector<Expression> group_by;
        std::optional<Expression> having;
        std::vector<Ordering> order_by;
        std::optional<std::uint64_t> limit;
    };

    struct Binding {
        std::string name;
        Expression expression;
    };

    struct Program {
        std::vector<Binding> bindings;
        Query query;
    };


    // Construct operands in place so nested temporaries move into the vector.
    template<class... Args>
    [[nodiscard]] Expression op(Opcode opcode, Args&&... args)
    {
        Operation operation{opcode, {}};
        operation.operands.reserve(sizeof...(args));
        (operation.operands.emplace_back(std::forward<Args>(args)), ...);
        return operation;
    }

    [[nodiscard]] inline Expression subquery(Query query)
    {
        return std::make_shared<const Query>(std::move(query));
    }

    [[nodiscard]] inline Expression field_of(Expression source, Field field)
    {
        return FieldAccess{std::make_shared<const Expression>(std::move(source)), field};
    }

} // namespace logweaver::impl::query
