// File: src/query/operations.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "semantic.hpp"

#include <algorithm>
#include <array>


namespace logweaver::impl::query {

    std::string type_name(const ResultType& type)
    {
        std::string result;
        if (const auto* scalar = std::get_if<ScalarType>(&type.shape)) {
            constexpr std::array names{"NULL", "boolean", "integer", "real", "text", "uuid", "binary"};
            result = names.at(static_cast<std::size_t>(*scalar));
        } else if (const auto* sequence = std::get_if<SequenceType>(&type.shape)) {
            result = sequence->kind == SequenceType::Kind::list ? "list<" : "collection<";
            result += sequence->element ? type_name(*sequence->element) : "?";
            result += '>';
        } else if (const auto* tuple = std::get_if<TupleType>(&type.shape)) {
            result = "tuple(";
            for (const auto& element : tuple->elements) {
                if (result.back() != '(')
                    result += ", ";
                result += type_name(element);
            }
            result += ')';
        } else {
            result = "record";
        }
        return type.nullable ? result + "?" : result;
    }


    bool comparable(const ResultType& type)
    {
        if (const auto* tuple = std::get_if<TupleType>(&type.shape))
            return std::ranges::all_of(tuple->elements, comparable);
        return std::holds_alternative<ScalarType>(type.shape);
    }


    namespace {

        using enum ScalarType;
        using Kind = SequenceType::Kind;
        using Error = SemanticErrorCode;

        bool is(const ResultType& type, ScalarType expected)
        {
            const auto* scalar = std::get_if<ScalarType>(&type.shape);
            return scalar && *scalar == expected;
        }

        bool numeric(const ResultType& type)
        {
            return is(type, integer) || is(type, real);
        }

        bool may_compare_null(const ResultType& type)
        {
            const auto* tuple = std::get_if<TupleType>(&type.shape);
            return type.nullable || (tuple && std::ranges::any_of(tuple->elements, may_compare_null));
        }

        // Find a common shape without rewriting the operands. An empty list
        // starts with an unconstrained element (null, non-nullable). A literal
        // NULL makes the corresponding level nullable.
        bool merge(ResultType& target, const ResultType& source)
        {
            const bool nullable = target.nullable || source.nullable;
            if (is(target, null)) {
                target = source;
            } else if (!is(source, null)) {
                if (numeric(target) && numeric(source)) {
                    if (is(source, real))
                        target.shape = real;
                } else if (auto* tuple = std::get_if<TupleType>(&target.shape)) {
                    const auto* other = std::get_if<TupleType>(&source.shape);
                    if (!other || tuple->elements.size() != other->elements.size())
                        return false;
                    for (std::size_t i = 0; i < tuple->elements.size(); ++i)
                        if (!merge(tuple->elements[i], other->elements[i]))
                            return false;
                } else if (auto* record = std::get_if<RecordType>(&target.shape)) {
                    const auto* other = std::get_if<RecordType>(&source.shape);
                    if (!other || record->fields.size() != other->fields.size())
                        return false;
                    for (std::size_t i = 0; i < record->fields.size(); ++i)
                        if (record->fields[i].name != other->fields[i].name ||
                            !merge(record->fields[i].type, other->fields[i].type))
                            return false;
                } else if (auto* seq = std::get_if<SequenceType>(&target.shape)) {
                    const auto* other = std::get_if<SequenceType>(&source.shape);
                    if (!other || seq->kind != other->kind)
                        return false;
                    auto element = *seq->element;
                    if (!merge(element, *other->element))
                        return false;
                    seq->element = std::make_shared<const ResultType>(std::move(element));
                } else if (target.shape != source.shape) {
                    return false;
                }
            }
            target.nullable = nullable;
            return true;
        }

        // Membership consumes a projected row as one value or an ordered tuple.
        ResultType membership_type(const ResultType& element)
        {
            const auto* row = std::get_if<RecordType>(&element.shape);
            if (!row)
                return element;
            if (row->fields.size() == 1) {
                auto type = row->fields.front().type;
                type.nullable |= element.nullable;
                return type;
            }
            TupleType tuple;
            for (const auto& field : row->fields)
                tuple.elements.push_back(field.type);
            return {std::move(tuple), element.nullable};
        }

        constexpr std::array op_names{
            "add", "subtract", "multiply", "divide", "modulo", "negate",
            "equal", "not_equal", "less", "less_equal", "greater", "greater_equal",
            "AND", "OR", "NOT", "IS NULL", "IS NOT NULL", "IN", "NOT IN", "EXISTS",
            "list", "tuple", "contains", "starts_with", "ends_with", "like", "concat", "substring",
            "length", "lower", "upper", "trim", "abs", "round", "floor", "ceil", "sqrt", "power",
            "COUNT", "SUM", "MIN", "MAX", "AVG", "FIRST", "LAST", "SINGLE"
        };
        static_assert(op_names.size() == static_cast<std::size_t>(Opcode::single) + 1);

        [[noreturn]] void fail(Opcode op, std::string message, Error code = Error::type_mismatch)
        {
            throw SemanticError(code, std::string(op_names[static_cast<std::size_t>(op)]) + " " + message, op);
        }

        void check_arity(Opcode op, std::size_t size)
        {
            using enum Opcode;
            std::size_t least = 2, most = 2;
            switch (op) {
            case list: case tuple:
                return;
            case logical_and: case logical_or: case concat:
                if (size >= 2)
                    return;
                fail(op, "requires at least two operands", Error::invalid_arity);
            case count:
                least = 0;
                most = 1;
                break;
            case substring:
                most = 3;
                break;
            case round:
                least = 1;
                break;
            case negate: case logical_not: case is_null: case is_not_null: case exists:
            case length: case lower: case upper: case trim: case abs: case floor: case ceil: case sqrt:
            case sum: case min: case max: case avg: case first: case last: case single:
                least = most = 1;
                break;
            default:
                break;
            }
            if (size < least || size > most)
                fail(op, "expected " + std::to_string(least) +
                     (least == most ? "" : ".." + std::to_string(most)) + " operands, got " +
                     std::to_string(size), Error::invalid_arity);
        }

        ResultType aggregate(AnalyzedOperation& operation)
        {
            using enum Opcode;
            const auto op = operation.opcode;
            const auto& operands = operation.operands;
            const auto* seq = operands.empty() ? nullptr : std::get_if<SequenceType>(&operands[0].type.shape);
            operation.group_aggregate = !seq;
            if (op == count)
                return {integer};
            const auto& input = operands[0].type;
            auto result = seq ? *seq->element : input;
            if (op == first || op == last || op == single) {
                if (!seq)
                    fail(op, "requires a list or collection, got " + type_name(input));
            } else if (op == sum || op == avg) {
                if (!numeric(result))
                    fail(op, "requires numeric elements, got " + type_name(result));
                if (op == avg)
                    result.shape = real;
            } else if (!comparable(result)) {
                fail(op, "requires comparable elements, got " + type_name(result));
            }
            // Empty input can yield NULL even for a non-nullable element.
            result.nullable = true;
            return result;
        }

        using Types = std::vector<const ResultType*>;

        ResultType scalar_operation(Opcode op, const Types& args)
        {
            using enum Opcode;
            const bool nullable = std::ranges::any_of(args, [](auto arg) { return arg->nullable; });
            auto require = [&](std::size_t index, bool matches, const char* expected) {
                if (!matches && !is(*args[index], null))
                    fail(op, "operand " + std::to_string(index + 1) + " expected " + expected +
                         ", got " + type_name(*args[index]));
            };
            auto compatible = [&](ResultType& type, const ResultType& next) {
                if (!merge(type, next))
                    fail(op, "incompatible types " + type_name(type) + " and " + type_name(next));
            };
            switch (op) {
            case list: {
                ResultType element{null};
                for (const auto* arg : args)
                    compatible(element, *arg);
                return list_of(std::move(element));
            }
            case tuple: {
                TupleType type;
                for (const auto* arg : args)
                    type.elements.push_back(*arg);
                return {std::move(type)};
            }
            case is_null: case is_not_null:
                return {boolean};
            case logical_and: case logical_or: case logical_not:
                for (std::size_t i = 0; i < args.size(); ++i)
                    require(i, is(*args[i], boolean), "boolean");
                return {boolean, nullable};
            case in: case not_in:
            case equal: case not_equal: case less: case less_equal: case greater: case greater_equal: {
                auto common = *args[0];
                if (op == in || op == not_in) {
                    const auto* sequence = std::get_if<SequenceType>(&args[1]->shape);
                    if (!sequence)
                        fail(op, "requires a list or collection, got " + type_name(*args[1]));
                    compatible(common, membership_type(*sequence->element));
                } else {
                    compatible(common, *args[1]);
                }
                if (!comparable(common))
                    fail(op, "cannot compare " + type_name(common));
                return {boolean, nullable || may_compare_null(common)};
            }
            case contains: case starts_with: case ends_with: case like:
            case concat: case lower: case upper: case trim: case substring:
                for (std::size_t i = 0; i < args.size(); ++i) {
                    const bool position = op == substring && i > 0;
                    require(i, is(*args[i], position ? integer : text), position ? "integer" : "text");
                }
                return {op == contains || op == starts_with || op == ends_with || op == like ? boolean : text,
                        nullable};
            case length:
                require(0, is(*args[0], text) || is(*args[0], binary) ||
                        std::holds_alternative<SequenceType>(args[0]->shape), "text, binary or list");
                return {integer, nullable};
            case add: case subtract: case multiply: case divide: case modulo: case negate:
            case abs: case round: case floor: case ceil: case sqrt: case power: {
                bool floating = op == divide || op == sqrt || op == power;
                for (std::size_t i = 0; i < args.size(); ++i) {
                    const bool integral = op == modulo || (op == round && i == 1);
                    require(i, integral ? is(*args[i], integer) : numeric(*args[i]), integral ? "integer" : "number");
                    floating |= is(*args[i], real);
                }
                return {floating ? real : integer, nullable};
            }
            default:
                fail(op, "unexpected scalar operation", Error::invalid_node);
            }
        }

    } // namespace


    AnalyzedExpression SemanticAnalyzer::operation(AnalyzedOperation op)
    {
        const auto code = op.opcode;
        if (static_cast<std::size_t>(code) >= op_names.size())
            throw SemanticError(Error::invalid_node, "Unknown opcode", code);
        check_arity(code, op.operands.size());
        if (code == Opcode::exists) {
            const auto& input = op.operands[0].type;
            if (!std::holds_alternative<SequenceType>(input.shape))
                fail(code, "requires a list or collection, got " + type_name(input));
            return {std::move(op), {ScalarType::boolean}};
        }
        if (code >= Opcode::count && code <= Opcode::single) {
            auto type = aggregate(op);
            return {std::move(op), std::move(type)};
        }

        // Scalar operations lift over aligned projections. IN consumes its
        // right operand as a set, so that sequence does not participate in alignment.
        Types types;
        types.reserve(op.operands.size());
        std::optional<std::size_t> source;
        bool nullable = false;
        for (const auto& arg : op.operands) {
            const bool membership = (code == Opcode::in || code == Opcode::not_in) && types.size() == 1;
            const auto* seq = std::get_if<SequenceType>(&arg.type.shape);
            if (!membership && seq && seq->kind == SequenceType::Kind::collection) {
                if (source && source != arg.source_id)
                    fail(code, "cannot combine unrelated collections", Error::unrelated_collections);
                source = arg.source_id;
                nullable |= arg.type.nullable;
                types.push_back(seq->element.get());
            } else {
                types.push_back(&arg.type);
            }
        }
        auto type = scalar_operation(code, types);
        if (source) {
            type = collection_of(std::move(type));
            type.nullable = nullable;
        }
        return {std::move(op), std::move(type), source};
    }

} // namespace logweaver::impl::query
