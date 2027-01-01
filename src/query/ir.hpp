// File: src/query/ir.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "types.hpp"
#include "source.hpp"
#include "../clockmetadata.hpp"
#include "../severity.hpp"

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
    using Value = std::variant<std::nullptr_t, bool, std::int64_t, double, std::string, Uuid, Binary,
                               Timestamp, Duration, Severity, Date, TimeOfDay, LocalDateTime>;

    enum class Opcode {
        add, subtract, multiply, divide, modulo, negate,
        equal, not_equal, less, less_equal, greater, greater_equal,
        logical_and, logical_or, logical_not,
        is_null, is_not_null, in, not_in, exists,
        list, tuple,
        contains, starts_with, ends_with, like, concat, substring, length, lower, upper, trim,
        abs, round, floor, ceil, sqrt, power,
        count, sum, min, max, avg,
        first, last, single, extract_date, extract_tod,
        positive, bit_and, bit_or, bit_xor, bit_not, shift_left, shift_right
    };

    struct Variable {
        std::string name; // Without the leading '$'.
    };

    struct NamedConstant {
        std::string name; // Without the leading '@'.
    };

    struct ComparisonChain;
    struct Query;
    struct Operation;
    struct FieldAccess;

    // A bare FieldRef refers to the current event. Copies share immutable
    // subqueries and field sources. Operations own their operands by value.
    using Subquery = std::shared_ptr<const Query>;
    struct Expression;

    struct Operation {
        Opcode opcode;
        std::vector<Expression> operands;
        bool nocase{};
    };

    struct FieldAccess {
        std::shared_ptr<const Expression> source;
        FieldRef field;
        SourceSpan name_span{};
    };

    struct ComparisonChain {
        std::vector<Expression> operands;
        std::vector<Opcode> operators; // Ordered comparisons only, checked by analysis.
        bool nocase{};
    };

    using ExpressionNode = std::variant<Value, FieldRef, Variable, NamedConstant, Operation,
                                        ComparisonChain, Subquery, FieldAccess>;

    struct Expression : ExpressionNode {
        using ExpressionNode::ExpressionNode;
        SourceSpan span{};
    };

    enum class Direction { ascending, descending };

    struct Ordering {
        Expression expression;
        Direction direction{Direction::ascending};
    };

    struct MainQuery {
        Expression predicate;
    };

    struct Query {
        std::optional<Expression> predicate;
        std::vector<Ordering> order_by;
        std::optional<std::uint64_t> limit;
    };

    struct Binding {
        std::string name;
        Expression expression;
        SourceSpan span{};
    };

    struct Program {
        std::vector<Binding> bindings;
        MainQuery query;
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

    [[nodiscard]] inline Expression field_of(Expression source, FieldRef field)
    {
        return FieldAccess{std::make_shared<const Expression>(std::move(source)), std::move(field)};
    }

} // namespace logweaver::impl::query
