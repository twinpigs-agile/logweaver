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
            constexpr std::array names{"NULL", "boolean", "integer", "real", "text", "uuid", "binary",
                                       "timestamp", "duration", "severity", "date", "time of day"};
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

        bool has_text(const ResultType& type)
        {
            if (const auto* tuple = std::get_if<TupleType>(&type.shape))
                return std::ranges::any_of(tuple->elements, has_text);
            if (const auto* seq = std::get_if<SequenceType>(&type.shape))
                return has_text(*seq->element);
            return is(type, text);
        }

        bool may_compare_null(const ResultType& type)
        {
            const auto* tuple = std::get_if<TupleType>(&type.shape);
            return type.nullable || (tuple && std::ranges::any_of(tuple->elements, may_compare_null));
        }

        // Find a common shape without rewriting the operands. An empty list
        // starts with an unconstrained element (null, non-nullable). A literal
        // NULL makes the corresponding level nullable.
        bool merge(ResultType& target, const ResultType& source, bool comparing = false)
        {
            const bool nullable = target.nullable || source.nullable;
            if (is(target, null)) {
                target = source;
            } else if (!is(source, null)) {
                const auto calendar = [](const ResultType& t) { return is(t, date) || is(t, time_of_day); };
                if (comparing && is(target, timestamp) && calendar(source)) {
                    target.shape = source.shape;
                } else if (comparing && calendar(target) && is(source, timestamp)) {
                    // The existing target already identifies the component.
                } else if (numeric(target) && numeric(source)) {
                    if (is(source, real))
                        target.shape = real;
                } else if (auto* tuple = std::get_if<TupleType>(&target.shape)) {
                    const auto* other = std::get_if<TupleType>(&source.shape);
                    if (!other || tuple->elements.size() != other->elements.size())
                        return false;
                    for (std::size_t i = 0; i < tuple->elements.size(); ++i)
                        if (!merge(tuple->elements[i], other->elements[i], comparing))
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

        constexpr std::array op_names{
            "add", "subtract", "multiply", "divide", "modulo", "negate",
            "equal", "not_equal", "less", "less_equal", "greater", "greater_equal",
            "AND", "OR", "NOT", "IS NULL", "IS NOT NULL", "IN", "NOT IN", "EXISTS",
            "list", "tuple", "contains", "starts_with", "ends_with", "like", "concat", "substring",
            "length", "lower", "upper", "trim", "abs", "round", "floor", "ceil", "sqrt", "power",
            "COUNT", "SUM", "MIN", "MAX", "AVG", "FIRST", "LAST", "SINGLE", "date", "tod",
            "unary +", "&", "|", "^", "~", "<<", ">>"
        };
        static_assert(op_names.size() == static_cast<std::size_t>(Opcode::shift_right) + 1);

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
            case substring:
                most = 3;
                break;
            case round:
                least = 1;
                break;
            case extract_date: case extract_tod:
            case positive: case bit_not:
            case negate: case logical_not: case is_null: case is_not_null: case exists:
            case length: case lower: case upper: case trim: case abs: case floor: case ceil: case sqrt:
            case count: case sum: case min: case max: case avg: case first: case last: case single:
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

        ResultType aggregate(const AnalyzedOperation& operation)
        {
            using enum Opcode;
            const auto op = operation.opcode;
            const auto& input = operation.operands[0].type;
            const auto* seq = std::get_if<SequenceType>(&input.shape);
            if (!seq)
                fail(op, "requires a list or collection, got " + type_name(input), Error::invalid_aggregate);
            if (op == count)
                return {integer};
            auto result = *seq->element;
            if (op == sum || op == avg) {
                if (!numeric(result))
                    fail(op, "requires numeric elements, got " + type_name(result), Error::invalid_aggregate);
                if (op == avg)
                    result.shape = real;
            } else if ((op == min || op == max) && !comparable(result)) {
                fail(op, "requires comparable elements, got " + type_name(result), Error::invalid_aggregate);
            }
            result.nullable = true; // An empty sequence can yield NULL.
            return result;
        }

        using Types = std::vector<const ResultType*>;

        ResultType temporal(Opcode op, const Types& args)
        {
            using enum Opcode;
            const auto& a = *args[0];
            if (op == negate && is(a, duration))
                return {duration, true};
            if (args.size() == 2) {
                const auto& b = *args[1];
                if (op == add || op == subtract) {
                    if (is(a, timestamp) && is(b, duration))
                        return {timestamp, true};
                    if (op == add && is(a, duration) && is(b, timestamp))
                        return {timestamp, true};
                    if (is(a, duration) && is(b, duration))
                        return {duration, true};
                    if (op == subtract && is(a, timestamp) && is(b, timestamp))
                        return {duration, true};
                }
                if (op == multiply && ((is(a, duration) && is(b, integer)) ||
                                       (is(a, integer) && is(b, duration))))
                    return {duration, true};
                if (op == divide && is(a, duration) && is(b, duration))
                    return {real, true};
            }
            fail(op, "unsupported temporal operands " + type_name(a) +
                     (args.size() == 2 ? " and " + type_name(*args[1]) : ""));
        }

        ResultType comparison(Opcode op, const ResultType& left, const ResultType& right)
        {
            const auto common = comparison_type(left, right);
            if (!common)
                fail(op, "expected compatible operands, got " + type_name(left) + " and " + type_name(right));
            if (!comparable(*common))
                fail(op, "cannot compare " + type_name(*common));
            return {boolean, may_compare_null(*common)};
        }

        // A scalar between two collections must not hide a change of source.
        struct Alignment {
            std::optional<std::size_t> source;
            bool nullable{};

            const ResultType& element(const AnalyzedExpression& arg, Opcode op)
            {
                const auto* seq = std::get_if<SequenceType>(&arg.type.shape);
                if (!seq || seq->kind != Kind::collection)
                    return arg.type;
                if (source && source != arg.source_id)
                    fail(op, "cannot combine unrelated collections", Error::unrelated_collections);
                source = arg.source_id;
                nullable |= arg.type.nullable;
                return *seq->element;
            }

            ResultType lift(ResultType type) const
            {
                if (!source)
                    return type;
                auto result = collection_of(std::move(type));
                result.nullable = nullable;
                return result;
            }
        };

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
            case positive:
                require(0, numeric(*args[0]) || is(*args[0], duration), "number or duration");
                return *args[0];
            case bit_and: case bit_or: case bit_xor: case bit_not: case shift_left: case shift_right:
                for (std::size_t i = 0; i < args.size(); ++i)
                    require(i, is(*args[i], integer), "integer");
                return {integer, nullable || op == shift_left || op == shift_right};
            case extract_date: case extract_tod:
                if (!is(*args[0], timestamp))
                    fail(op, "requires a timestamp, got " + type_name(*args[0]));
                return {op == extract_date ? date : time_of_day, nullable};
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
            case equal: case not_equal: case less: case less_equal: case greater: case greater_equal:
                return comparison(op, *args[0], *args[1]);
            case in: case not_in: {
                const auto* sequence = std::get_if<SequenceType>(&args[1]->shape);
                if (!sequence)
                    fail(op, "requires a list or collection, got " + type_name(*args[1]));
                auto result = comparison(op, *args[0], *sequence->element);
                result.nullable |= nullable;
                return result;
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
                if (std::ranges::any_of(args, [](auto arg) { return is(*arg, timestamp) || is(*arg, duration); }))
                    return temporal(op, args);
                bool floating = op == divide || op == sqrt || op == power;
                for (std::size_t i = 0; i < args.size(); ++i) {
                    const bool integral = op == modulo || (op == round && i == 1);
                    require(i, integral ? is(*args[i], integer) : numeric(*args[i]), integral ? "integer" : "number");
                    floating |= is(*args[i], real);
                }
                // Scalar arithmetic can fail even with non-null operands.
                const bool can_fail = op == add || op == subtract || op == multiply || op == divide ||
                                      op == modulo || op == sqrt || op == power ||
                                      (!floating && (op == negate || op == abs));
                return {floating ? real : integer, nullable || can_fail};
            }
            default:
                fail(op, "unexpected scalar operation", Error::invalid_node);
            }
        }

    } // namespace


    std::optional<ResultType> common_type(ResultType left, const ResultType& right)
    {
        if (!merge(left, right))
            return std::nullopt;
        return left;
    }


    std::optional<ResultType> comparison_type(ResultType left, const ResultType& right)
    {
        if (!merge(left, right, true))
            return std::nullopt;
        return left;
    }


    AnalyzedExpression SemanticAnalyzer::operation(AnalyzedOperation op)
    {
        const auto code = op.opcode;
        if (static_cast<std::size_t>(code) >= op_names.size())
            throw SemanticError(Error::invalid_node, "Unknown opcode", code);
        check_arity(code, op.operands.size());
        if (op.nocase) {
            const bool valid = (code >= Opcode::equal && code <= Opcode::greater_equal) ||
                               code == Opcode::in || code == Opcode::not_in ||
                               (code >= Opcode::contains && code <= Opcode::like);
            if (!valid || (!has_text(op.operands[0].type) && !has_text(op.operands[1].type)))
                fail(code, "NOCASE requires a text comparison");
        }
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

        Alignment alignment;
        Types types;
        types.reserve(op.operands.size());
        for (const auto& arg : op.operands) {
            // Membership consumes its right sequence independently of the probe.
            const bool set = (code == Opcode::in || code == Opcode::not_in) && types.size() == 1;
            types.push_back(set ? &arg.type : &alignment.element(arg, code));
        }
        auto type = scalar_operation(code, types);
        return {std::move(op), alignment.lift(std::move(type)), alignment.source};
    }


    AnalyzedExpression SemanticAnalyzer::visit(const ComparisonChain& input, Source source)
    {
        using enum Opcode;
        if (input.operators.empty() || input.operands.size() != input.operators.size() + 1)
            throw SemanticError(Error::invalid_chain, "Expected one ordering operator between adjacent operands");
        const auto ascending = [](Opcode op) { return op == less || op == less_equal; };
        for (const auto op : input.operators) {
            if (!ascending(op) && op != greater && op != greater_equal)
                throw SemanticError(Error::invalid_chain, "Chain requires <, <=, > or >=", op);
            if (ascending(op) != ascending(input.operators.front()))
                throw SemanticError(Error::mixed_directions, "Comparison chain changes direction", op);
        }

        AnalyzedComparisonChain chain{{}, input.operators, input.nocase};
        chain.operands.reserve(input.operands.size());
        Alignment alignment;
        ResultType type{boolean};
        const ResultType* previous = nullptr;
        for (std::size_t i = 0; i < input.operands.size(); ++i) {
            const auto code = input.operators[i ? i - 1 : 0];
            const auto& operand = chain.operands.emplace_back(expression(input.operands[i], source));
            const auto& current = alignment.element(operand, code);
            if (previous) {
                type.nullable |= comparison(code, *previous, current).nullable;
                if (input.nocase && !has_text(*previous) && !has_text(current))
                    fail(code, "NOCASE requires text on every edge");
            }
            previous = &current; // Stable in the reserved vector.
        }
        return {std::move(chain), alignment.lift(std::move(type)), alignment.source};
    }

} // namespace logweaver::impl::query
