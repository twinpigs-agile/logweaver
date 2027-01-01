// File: src/query/semantic.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "ir.hpp"

#include <map>
#include <set>
#include <stdexcept>


namespace logweaver::impl::query {

    enum class SemanticErrorCode {
        unknown_field, unknown_constant, duplicate_binding, reserved_binding,
        undefined_variable, cyclic_binding, invalid_node, invalid_arity, type_mismatch,
        unrelated_collections, invalid_main_predicate, invalid_subquery_predicate,
        invalid_ordering, invalid_aggregate, invalid_chain, mixed_directions, missing_time_lower_bound,
        invalid_date, invalid_time_of_day, invalid_offset, duplicate_parameter, parameter_conflict,
        invalid_parameter, missing_parameter, unexpected_parameter, parameter_type, invalid_null, complexity_limit
    };

    struct SemanticError : std::runtime_error {
        SemanticErrorCode code;
        std::optional<Opcode> opcode;
        std::string name; // Offending field or variable, where applicable.
        std::string binding; // Enclosing binding, if any.

        SourceSpan span{};

        SemanticError(SemanticErrorCode code, std::string message,
                      std::optional<Opcode> opcode = {}, std::string name = {}, SourceSpan span = {});
    };

    struct AnalyzedExpression;
    struct AnalyzedQuery;

    enum class Builtin { now };

    struct BindingRef {
        std::size_t index;
        bool operator==(const BindingRef&) const = default;
    };

    struct ResolvedField {
        std::size_t index;
        std::shared_ptr<const AnalyzedExpression> source; // Empty for the current row.
        bool operator==(const ResolvedField&) const;
    };

    struct AnalyzedOperation {
        Opcode opcode;
        std::vector<AnalyzedExpression> operands;
        bool nocase{};
        bool operator==(const AnalyzedOperation&) const = default;
    };

    struct AnalyzedComparisonChain {
        std::vector<AnalyzedExpression> operands;
        std::vector<Opcode> operators;
        bool nocase{};
        bool operator==(const AnalyzedComparisonChain&) const = default;
    };

    using AnalyzedSubquery = std::shared_ptr<const AnalyzedQuery>;

    struct AnalyzedExpression {
        std::variant<Value, ResolvedField, BindingRef, Builtin, AnalyzedOperation,
                     AnalyzedSubquery, AnalyzedComparisonChain> node;
        ResultType type;
        // Present only for collections. Equal IDs identify aligned rows within this program.
        std::optional<std::size_t> source_id{};
        SourceSpan span{};
        bool operator==(const AnalyzedExpression& other) const
        {
            return node == other.node && type == other.type && source_id == other.source_id;
        }
    };

    struct AnalyzedOrdering {
        AnalyzedExpression expression;
        Direction direction;
    };

    struct AnalyzedQuery {
        std::size_t source_id{};
        std::optional<AnalyzedExpression> predicate;
        std::vector<AnalyzedOrdering> order_by;
        std::optional<std::uint64_t> limit;
        static const RecordType& schema() { return event_schema(); }
    };

    struct AnalyzedMainQuery {
        // Complete predicate, including any non-extractable edges of a chain.
        std::shared_ptr<const AnalyzedExpression> predicate;
        static const RecordType& schema() { return event_schema(); }
    };

    struct TimeBoundary {
        // Aliases an operand in the immutable, independently owned predicate.
        std::shared_ptr<const AnalyzedExpression> value;
        bool inclusive;
        bool calendar{};
    };

    struct TimeScope {
        std::vector<TimeBoundary> lower;
        std::vector<TimeBoundary> upper;
    };

    struct AnalyzedBinding {
        std::string name;
        AnalyzedExpression expression;
        bool depends_on_events{};
    };

    struct ParameterDeclaration {
        std::string name;
        ResultType type;
        SourceSpan first_use{};
        bool operator==(const ParameterDeclaration& other) const;
    };

    using ParameterDeclarations = std::vector<ParameterDeclaration>;

    struct AnalyzedProgram {
        std::vector<AnalyzedBinding> bindings; // Original declaration order.
        TimeScope time_scope;
        AnalyzedMainQuery query;
        ParameterDeclarations parameters{};
    };

    [[nodiscard]] std::string type_name(const ResultType& type);
    // Use the same recursive compatibility rules during analysis and lowering.
    [[nodiscard]] std::optional<ResultType> common_type(ResultType left, const ResultType& right);
    [[nodiscard]] std::optional<ResultType> comparison_type(ResultType left, const ResultType& right);
    [[nodiscard]] bool comparable(const ResultType& type);

    // The program and predicate share local binding and subquery identities.
    class AnalyzedSearch {
    public:
        const AnalyzedProgram& program() const { return program_; }
        const AnalyzedExpression& navigation() const { return navigation_; }

    private:
        friend class SemanticAnalyzer;
        AnalyzedSearch(AnalyzedProgram program, AnalyzedExpression navigation)
            : program_(std::move(program)), navigation_(std::move(navigation)) {}

        AnalyzedProgram program_;
        AnalyzedExpression navigation_;
    };

    class SemanticAnalyzer {
    public:
        [[nodiscard]] static AnalyzedExpression literal(const Value&);
        [[nodiscard]] static AnalyzedProgram analyze(const Program& program, const ParameterDeclarations& = {});
        [[nodiscard]] static AnalyzedSearch analyze_search(const Program&, const Expression&,
                                                           const ParameterDeclarations& = {});

    private:
        enum class State { unresolved, evaluating, resolved };
        using Source = const RecordType*; // No current event in a binding.

        SemanticAnalyzer(const Program&, const ParameterDeclarations&);
        AnalyzedMainQuery analyze_main();
        const AnalyzedExpression& resolve(std::size_t index);
        AnalyzedQuery query(const Query& input, std::size_t id);
        AnalyzedExpression expression(const Expression& input, Source source);
        AnalyzedExpression visit(const Value&, Source);
        AnalyzedExpression visit(const FieldRef&, Source);
        AnalyzedExpression visit(const Variable&, Source);
        AnalyzedExpression visit(const NamedConstant&, Source);
        AnalyzedExpression visit(const ComparisonChain&, Source);
        AnalyzedExpression visit(const Operation&, Source);
        AnalyzedExpression visit(const Subquery&, Source);
        AnalyzedExpression visit(const FieldAccess&, Source);
        static AnalyzedExpression operation(AnalyzedOperation op);
        bool depends_on_events(const AnalyzedExpression& value) const;
        TimeScope time_scope(const std::shared_ptr<const AnalyzedExpression>& predicate) const;

        const Program& input_;
        ParameterDeclarations parameters_;
        std::vector<AnalyzedBinding> bindings_;
        std::vector<State> states_;
        std::map<std::string, std::size_t> names_;
        std::map<const Query*, AnalyzedSubquery> queries_;
        std::set<const Expression*> active_;
        struct Cost { unsigned depth{1}; std::size_t nodes{1}; };
        std::vector<Cost> costs_;
        std::vector<Cost> binding_costs_;
    };

} // namespace logweaver::impl::query
