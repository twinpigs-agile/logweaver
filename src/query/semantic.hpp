// File: src/query/semantic.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "ir.hpp"

#include <map>
#include <set>
#include <stdexcept>


namespace logweaver::impl::query {

    enum class SemanticErrorCode {
        unknown_field, ambiguous_field, duplicate_output, duplicate_binding,
        undefined_variable, cyclic_binding, invalid_node, invalid_arity, type_mismatch,
        unrelated_collections, invalid_source, invalid_predicate, invalid_grouping,
        invalid_ordering, invalid_aggregate
    };

    struct SemanticError : std::runtime_error {
        SemanticErrorCode code;
        std::optional<Opcode> opcode;
        std::string name; // Offending field or variable, where applicable.
        std::string binding; // Enclosing binding, if any.

        SemanticError(SemanticErrorCode code, std::string message,
                      std::optional<Opcode> opcode = {}, std::string name = {});
    };

    struct AnalyzedExpression;
    struct AnalyzedQuery;

    enum class Builtin { now };

    struct BindingRef {
        std::size_t index;
        bool operator==(const BindingRef&) const = default;
    };

    struct ProjectionRef {
        std::size_t index;
        bool operator==(const ProjectionRef&) const = default;
    };

    struct ResolvedField {
        std::size_t index;
        std::shared_ptr<const AnalyzedExpression> source; // Empty for the current row.
        bool operator==(const ResolvedField&) const;
    };

    struct AnalyzedOperation {
        Opcode opcode;
        std::vector<AnalyzedExpression> operands;
        bool group_aggregate{}; // Reduces the current group, rather than an explicit sequence.
        bool operator==(const AnalyzedOperation&) const = default;
    };

    using AnalyzedSubquery = std::shared_ptr<const AnalyzedQuery>;

    struct AnalyzedExpression {
        std::variant<Value, ResolvedField, BindingRef, Builtin, AnalyzedOperation,
                     AnalyzedSubquery, ProjectionRef> node;
        ResultType type;
        // Present only for collections. Equal IDs identify aligned rows within this program.
        std::optional<std::size_t> source_id{};
        bool operator==(const AnalyzedExpression&) const = default;
    };

    struct AnalyzedOrdering {
        AnalyzedExpression expression;
        Direction direction;
    };

    struct AnalyzedQuery {
        std::size_t source_id{};
        std::optional<AnalyzedExpression> from;
        std::vector<AnalyzedExpression> select; // Empty preserves the input schema.
        RecordType schema; // Output names and types in projection order.
        std::optional<AnalyzedExpression> where;
        std::vector<AnalyzedExpression> group_by;
        std::optional<AnalyzedExpression> having;
        std::vector<AnalyzedOrdering> order_by;
        std::optional<std::uint64_t> limit;
    };

    struct AnalyzedBinding {
        std::string name;
        AnalyzedExpression expression;
    };

    struct AnalyzedProgram {
        std::vector<AnalyzedBinding> bindings; // Original declaration order.
        AnalyzedQuery query;
    };

    [[nodiscard]] std::string type_name(const ResultType& type);
    [[nodiscard]] bool comparable(const ResultType& type);

    class SemanticAnalyzer {
    public:
        [[nodiscard]] static AnalyzedProgram analyze(const Program& program);

    private:
        enum class State { unresolved, evaluating, resolved };
        using Source = const RecordType*; // No current row in a binding or FROM.

        explicit SemanticAnalyzer(const Program& program);
        const AnalyzedExpression& resolve(std::size_t index);
        AnalyzedQuery query(const Query& input, std::size_t id);
        AnalyzedExpression expression(const Expression& input, Source source);
        AnalyzedExpression visit(const Value&, Source);
        AnalyzedExpression visit(const FieldRef&, Source);
        AnalyzedExpression visit(const Variable&, Source);
        AnalyzedExpression visit(const Operation&, Source);
        AnalyzedExpression visit(const Subquery&, Source);
        AnalyzedExpression visit(const FieldAccess&, Source);
        static AnalyzedExpression operation(AnalyzedOperation op);

        const Program& input_;
        std::vector<AnalyzedBinding> bindings_;
        std::vector<State> states_;
        std::map<std::string, std::size_t> names_;
        std::map<const Query*, AnalyzedSubquery> queries_;
        std::set<const Expression*> active_;
    };

} // namespace logweaver::impl::query
