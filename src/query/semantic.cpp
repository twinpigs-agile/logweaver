// File: src/query/semantic.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "semantic.hpp"

#include <algorithm>
#include <array>


namespace logweaver::impl::query {

    namespace {

        using Error = SemanticErrorCode;

        std::string field_name(const FieldRef& ref)
        {
            if (const auto* named = std::get_if<NamedField>(&ref))
                return named->name;
            constexpr std::array names{
                "storage_id", "counter", "record_crc", "ring", "received_ns", "time_base",
                "monotonic_ns", "utc_ns", "hostname", "process", "pid", "tid", "severity",
                "tag", "message", "format", "blob"
            };
            const auto index = static_cast<std::size_t>(std::get<Field>(ref));
            if (index >= names.size())
                throw SemanticError(Error::invalid_node, "Invalid predefined field");
            return names[index];
        }

        std::optional<std::size_t> find_field(const RecordType& schema, const std::string& name)
        {
            for (std::size_t i = 0; i < schema.fields.size(); ++i)
                if (field_name(schema.fields[i].name) == name)
                    return i;
            return {};
        }

        std::size_t lookup(const RecordType* schema, const FieldRef& field)
        {
            const auto name = field_name(field);
            if (schema) {
                if (const auto index = find_field(*schema, name))
                    return *index;
            }
            throw SemanticError(Error::unknown_field, "Unknown field '" + name + "'", {}, name);
        }

        const ResultType* collection_element(const ResultType& type)
        {
            const auto* sequence = std::get_if<SequenceType>(&type.shape);
            return sequence && sequence->kind == SequenceType::Kind::collection ? sequence->element.get() : nullptr;
        }

        // Aggregation belongs to a query scope. Subqueries and resolved bindings
        // have already been checked in their own scopes.
        std::optional<Opcode> group_operation(const AnalyzedExpression& expr)
        {
            if (const auto* op = std::get_if<AnalyzedOperation>(&expr.node)) {
                if (op->group_aggregate)
                    return op->opcode;
                for (const auto& arg : op->operands)
                    if (const auto found = group_operation(arg))
                        return found;
            }
            if (const auto* field = std::get_if<ResolvedField>(&expr.node); field && field->source)
                return group_operation(*field->source);
            return {};
        }

        bool grouped(const AnalyzedExpression& expr)
        {
            return group_operation(expr).has_value();
        }

        void check_group(const AnalyzedExpression& expr, const AnalyzedQuery& query, const RecordType& row)
        {
            if (std::ranges::find(query.group_by, expr) != query.group_by.end())
                return;
            if (const auto* field = std::get_if<ResolvedField>(&expr.node)) {
                if (field->source)
                    return check_group(*field->source, query, row);
                const auto name = field_name(row.fields[field->index].name);
                throw SemanticError(Error::invalid_grouping, "Ungrouped field '" + name + "'", {}, name);
            }
            if (const auto* op = std::get_if<AnalyzedOperation>(&expr.node); op && !op->group_aggregate)
                for (const auto& arg : op->operands)
                    check_group(arg, query, row);
        }

        void predicate(const AnalyzedExpression& expr, const char* clause)
        {
            const auto* scalar = std::get_if<ScalarType>(&expr.type.shape);
            if (!scalar || *scalar != ScalarType::boolean)
                throw SemanticError(Error::invalid_predicate, std::string(clause) +
                    " requires a scalar boolean, got " + type_name(expr.type));
        }

        FieldRef output_name(const Projection& projection, std::size_t index)
        {
            if (projection.alias)
                return NamedField{*projection.alias};
            if (const auto* field = std::get_if<FieldRef>(&projection.expression))
                return *field;
            if (const auto* access = std::get_if<FieldAccess>(&projection.expression))
                return access->field;
            return NamedField{"column_" + std::to_string(index + 1)};
        }

    } // namespace


    SemanticError::SemanticError(SemanticErrorCode code, std::string message,
                                 std::optional<Opcode> opcode, std::string name)
        : std::runtime_error(std::move(message)), code(code), opcode(opcode), name(std::move(name))
    {}


    bool ResolvedField::operator==(const ResolvedField& other) const
    {
        return index == other.index && (source == other.source ||
            (source && other.source && *source == *other.source));
    }


    SemanticAnalyzer::SemanticAnalyzer(const Program& program)
        : input_(program), bindings_(program.bindings.size()), states_(program.bindings.size(), State::unresolved)
    {
        for (std::size_t i = 0; i < bindings_.size(); ++i) {
            const auto& name = input_.bindings[i].name;
            if (name == "NOW" || !names_.emplace(name, i).second)
                throw SemanticError(Error::duplicate_binding, "Duplicate or reserved binding $" + name, {}, name);
            bindings_[i].name = name;
        }
    }


    AnalyzedProgram SemanticAnalyzer::analyze(const Program& program)
    {
        SemanticAnalyzer pass(program);
        for (std::size_t i = 0; i < program.bindings.size(); ++i)
            pass.resolve(i);
        auto main = pass.query(program.query, 0);
        return {std::move(pass.bindings_), std::move(main)};
    }


    const AnalyzedExpression& SemanticAnalyzer::resolve(std::size_t index)
    {
        auto& binding = bindings_[index];
        if (states_[index] == State::evaluating)
            throw SemanticError(Error::cyclic_binding, "Cyclic binding $" + binding.name, {}, binding.name);
        if (states_[index] == State::unresolved) {
            states_[index] = State::evaluating;
            try {
                binding.expression = expression(input_.bindings[index].expression, nullptr);
            } catch (SemanticError& error) {
                if (error.binding.empty())
                    error.binding = binding.name;
                throw;
            }
            states_[index] = State::resolved;
        }
        return binding.expression;
    }


    AnalyzedExpression SemanticAnalyzer::expression(const Expression& input, Source source)
    {
        if (input.valueless_by_exception() || !active_.insert(&input).second)
            throw SemanticError(Error::invalid_node, "Invalid or cyclic expression");
        auto result = std::visit([&](const auto& node) { return visit(node, source); }, input);
        active_.erase(&input);
        return result;
    }


    AnalyzedExpression SemanticAnalyzer::visit(const Value& value, Source)
    {
        using enum ScalarType;
        constexpr std::array types{null, boolean, integer, real, text, uuid, binary};
        static_assert(types.size() == std::variant_size_v<Value>);
        if (value.valueless_by_exception())
            throw SemanticError(Error::invalid_node, "Invalid literal");
        const auto type = types[value.index()];
        return {value, {type, type == null}};
    }


    AnalyzedExpression SemanticAnalyzer::visit(const Variable& variable, Source)
    {
        if (variable.name == "NOW")
            return {Builtin::now, {ScalarType::integer}};
        const auto found = names_.find(variable.name);
        if (found == names_.end())
            throw SemanticError(Error::undefined_variable, "Undefined variable $" + variable.name, {}, variable.name);
        const auto& target = resolve(found->second);
        return {BindingRef{found->second}, target.type, target.source_id};
    }


    AnalyzedExpression SemanticAnalyzer::visit(const FieldRef& field, Source source)
    {
        const auto index = lookup(source, field);
        return {ResolvedField{index, {}}, source->fields[index].type};
    }


    AnalyzedExpression SemanticAnalyzer::visit(const FieldAccess& access, Source source)
    {
        if (!access.source)
            throw SemanticError(Error::invalid_node, "Missing field source", {}, field_name(access.field));
        auto base = std::make_shared<const AnalyzedExpression>(expression(*access.source, source));
        const auto* element = collection_element(base->type);
        const auto& type = element ? *element : base->type;
        const auto* record = std::get_if<RecordType>(&type.shape);
        if (!record)
            throw SemanticError(Error::type_mismatch, "Field '" + field_name(access.field) +
                "' requires a record, got " + type_name(base->type), {}, field_name(access.field));
        const auto index = lookup(record, access.field);
        auto result = record->fields[index].type;
        result.nullable |= type.nullable;
        if (element) {
            result = collection_of(std::move(result));
            result.nullable = base->type.nullable;
        }
        return {ResolvedField{index, base}, std::move(result), base->source_id};
    }


    AnalyzedExpression SemanticAnalyzer::visit(const Subquery& nested, Source)
    {
        if (!nested)
            throw SemanticError(Error::invalid_node, "Missing subquery");
        // Shared IR subqueries denote the same row sequence. A pending entry
        // also guards against a recursive graph built outside the helpers.
        const auto [it, inserted] = queries_.try_emplace(nested.get());
        if (inserted)
            it->second = std::make_shared<const AnalyzedQuery>(query(*nested, queries_.size()));
        else if (!it->second)
            throw SemanticError(Error::invalid_node, "Cyclic subquery");
        const auto& result = it->second;
        return {result, collection_of({result->schema}), result->source_id};
    }


    AnalyzedExpression SemanticAnalyzer::visit(const Operation& input, Source source)
    {
        AnalyzedOperation op{input.opcode, {}};
        op.operands.reserve(input.operands.size());
        for (const auto& child : input.operands)
            op.operands.push_back(expression(child, source));
        auto result = operation(std::move(op));
        const auto& resolved = std::get<AnalyzedOperation>(result.node);
        if (resolved.group_aggregate && (!source || std::ranges::any_of(resolved.operands, grouped)))
            throw SemanticError(Error::invalid_aggregate, source ? "Nested group aggregate" :
                                "Aggregate requires a query source", input.opcode);
        return result;
    }


    AnalyzedQuery SemanticAnalyzer::query(const Query& input, std::size_t id)
    {
        AnalyzedQuery result;
        result.source_id = id;
        result.limit = input.limit;
        const auto* row = &event_schema();
        if (input.from) {
            result.from = expression(*input.from, nullptr);
            const auto* element = collection_element(result.from->type);
            row = element ? std::get_if<RecordType>(&element->shape) : nullptr;
            if (!row)
                throw SemanticError(Error::invalid_source, "FROM requires a collection of records, got " +
                                    type_name(result.from->type));
        }

        if (input.where) {
            result.where = expression(*input.where, row);
            if (const auto opcode = group_operation(*result.where))
                throw SemanticError(Error::invalid_aggregate, "Group aggregate in WHERE", opcode);
            predicate(*result.where, "WHERE");
        }
        for (const auto& key : input.group_by) {
            auto value = expression(key, row);
            if (const auto opcode = group_operation(value))
                throw SemanticError(Error::invalid_aggregate, "Group aggregate in GROUP BY", opcode);
            if (!comparable(value.type))
                throw SemanticError(Error::invalid_grouping, "Invalid GROUP BY type " + type_name(value.type));
            result.group_by.push_back(std::move(value));
        }

        if (input.select.empty())
            result.schema = *row;
        for (const auto& projection : input.select) {
            auto value = expression(projection.expression, row);
            auto field = output_name(projection, result.select.size());
            const auto name = field_name(field);
            if (find_field(result.schema, name))
                throw SemanticError(Error::duplicate_output, "Duplicate output '" + name + "'", {}, name);
            if (collection_element(value.type))
                throw SemanticError(Error::type_mismatch, "SELECT requires a value per row, got " +
                                    type_name(value.type), {}, name);
            result.schema.fields.push_back({std::move(field), value.type});
            result.select.push_back(std::move(value));
        }

        if (input.having) {
            result.having = expression(*input.having, row);
            predicate(*result.having, "HAVING");
        }

        // A standalone ORDER BY name can refer to an output column. Do not
        // silently prefer a different input column with the same name.
        const auto ordering = [&](const Expression& key) -> AnalyzedExpression {
            if (const auto* ref = std::get_if<FieldRef>(&key); ref && !result.select.empty()) {
                const auto name = field_name(*ref);
                if (const auto index = find_field(result.schema, name)) {
                    const auto& output = result.select[*index];
                    if (find_field(*row, name) && output != visit(*ref, row))
                        throw SemanticError(Error::ambiguous_field, "Ambiguous ORDER BY '" + name + "'", {}, name);
                    return {ProjectionRef{*index}, output.type};
                }
            }
            return expression(key, row);
        };
        bool aggregate = std::ranges::any_of(result.select, grouped) || (result.having && grouped(*result.having));
        for (const auto& key : input.order_by) {
            auto value = ordering(key.expression);
            if (key.direction != Direction::ascending && key.direction != Direction::descending)
                throw SemanticError(Error::invalid_ordering, "Invalid ORDER BY direction");
            if (!comparable(value.type))
                throw SemanticError(Error::invalid_ordering, "Invalid ORDER BY type " + type_name(value.type));
            aggregate |= grouped(value);
            result.order_by.push_back({std::move(value), key.direction});
        }

        if (aggregate || !result.group_by.empty()) {
            if (result.select.empty()) {
                for (std::size_t i = 0; i < row->fields.size(); ++i)
                    check_group({ResolvedField{i, {}}, row->fields[i].type}, result, *row);
            }
            for (const auto& value : result.select)
                check_group(value, result, *row);
            if (result.having)
                check_group(*result.having, result, *row);
            for (const auto& key : result.order_by)
                check_group(key.expression, result, *row);
        } else if (result.having) {
            throw SemanticError(Error::invalid_grouping, "HAVING requires grouping or an aggregate");
        }
        return result;
    }

} // namespace logweaver::impl::query
