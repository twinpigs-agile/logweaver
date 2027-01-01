// File: src/query/semantic.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "semantic.hpp"
#include "names.hpp"

#include <algorithm>
#include <array>
#include <chrono>


namespace logweaver::impl::query {

    namespace {

        using Error = SemanticErrorCode;

        std::string field_name(const FieldRef& ref)
        {
            if (const auto* named = std::get_if<NamedField>(&ref))
                return named->name;
            constexpr std::array names{
                "storage_id", "counter", "record_crc", "ring", "received_ns", "time_base",
                "monotonic_ns", "time", "hostname", "process", "pid", "tid", "severity",
                "tag", "message", "format", "blob", "utc_offset", "local_time"
            };
            const auto index = static_cast<std::size_t>(std::get<Field>(ref));
            if (index >= names.size())
                throw SemanticError(Error::invalid_node, "Invalid predefined field");
            return names[index];
        }

        std::optional<std::size_t> find_field(const RecordType& schema, const std::string& name)
        {
            const auto key = folded(name);
            for (std::size_t i = 0; i < schema.fields.size(); ++i)
                if (field_name(schema.fields[i].name) == key)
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

        void require_predicate(const AnalyzedExpression& expression, bool main)
        {
            const auto* scalar = std::get_if<ScalarType>(&expression.type.shape);
            if (!scalar || *scalar != ScalarType::boolean)
                throw SemanticError(main ? Error::invalid_main_predicate : Error::invalid_subquery_predicate,
                    std::string(main ? "Main query" : "Subquery") +
                    " requires a scalar boolean predicate, got " + type_name(expression.type), {}, {}, expression.span);
        }

        void validate(Date d)
        {
            using namespace std::chrono;
            if (d.year < int(year::min()) || d.year > int(year::max()) || d.month > 12 || d.day > 31 ||
                !year_month_day{year{d.year}, month{d.month}, day{d.day}}.ok())
                throw SemanticError(Error::invalid_date, "Invalid Gregorian date");
        }

        void validate(TimeOfDay time)
        {
            if (time.ns < 0 || time.ns >= 86'400'000'000'000LL)
                throw SemanticError(Error::invalid_time_of_day, "Expected a time from midnight up to but excluding 24:00");
        }

        bool parameter_shape(const ResultType& type, unsigned depth = 0)
        {
            if (depth > 32)
                return false;
            if (const auto* scalar = std::get_if<ScalarType>(&type.shape))
                return *scalar > ScalarType::null && *scalar <= ScalarType::time_of_day;
            if (type.nullable)
                return false;
            if (const auto* tuple = std::get_if<TupleType>(&type.shape))
                return std::ranges::all_of(tuple->elements, [depth](const auto& item) {
                    return parameter_shape(item, depth + 1);
                });
            const auto* list = std::get_if<SequenceType>(&type.shape);
            return !depth && list && list->kind == SequenceType::Kind::list && list->element &&
                   parameter_shape(*list->element, 1);
        }

        bool current_time(const AnalyzedExpression& expression)
        {
            const auto* field = std::get_if<ResolvedField>(&expression.node);
            return field && !field->source && event_schema().fields[field->index].name == FieldRef{Field::time};
        }

    } // namespace


    SemanticError::SemanticError(SemanticErrorCode code, std::string message,
                                 std::optional<Opcode> opcode, std::string name, SourceSpan span)
        : std::runtime_error(std::move(message)), code(code), opcode(opcode), name(std::move(name)), span(span)
    {}


    bool ResolvedField::operator==(const ResolvedField& other) const
    {
        return index == other.index && (source == other.source ||
            (source && other.source && *source == *other.source));
    }


    SemanticAnalyzer::SemanticAnalyzer(const Program& program, const ParameterDeclarations& parameters)
        : input_(program), parameters_(parameters), bindings_(program.bindings.size()), states_(program.bindings.size(), State::unresolved),
          binding_costs_(program.bindings.size())
    {
        for (std::size_t i = 0; i < bindings_.size(); ++i) {
            const auto& name = input_.bindings[i].name;
            if (folded(name) == "now")
                throw SemanticError(Error::reserved_binding, "Cannot redefine $NOW", {}, name, input_.bindings[i].span);
            if (!names_.emplace(folded(name), i).second)
                throw SemanticError(Error::duplicate_binding, "Duplicate binding $" + name, {}, name, input_.bindings[i].span);
            bindings_[i].name = name;
        }
        for (std::size_t i = 0; i < parameters.size(); ++i) {
            const auto& p = parameters[i];
            const auto key = folded(p.name);
            if (key == "now")
                throw SemanticError(Error::reserved_binding, "Cannot redefine $NOW", {}, p.name);
            if (key.empty() || !identifier_start(key.front()) || !std::ranges::all_of(key, identifier_part) ||
                !parameter_shape(p.type))
                throw SemanticError(Error::invalid_parameter, "Invalid parameter $" + p.name, {}, p.name);
            const auto [it, inserted] = names_.emplace(key, bindings_.size() + i);
            if (!inserted)
                throw SemanticError(it->second < bindings_.size() ? Error::parameter_conflict : Error::duplicate_parameter,
                                    "Conflicting parameter $" + p.name, {}, p.name,
                                    it->second < bindings_.size() ? input_.bindings[it->second].span : SourceSpan{});
        }
    }


    AnalyzedProgram SemanticAnalyzer::analyze(const Program& program, const ParameterDeclarations& parameters)
    {
        SemanticAnalyzer pass(program, parameters);
        auto main = pass.analyze_main();
        auto scope = pass.time_scope(main.predicate);
        return {std::move(pass.bindings_), std::move(scope), std::move(main), std::move(pass.parameters_)};
    }


    AnalyzedSearch SemanticAnalyzer::analyze_search(const Program& program, const Expression& navigation,
                                                     const ParameterDeclarations& parameters)
    {
        SemanticAnalyzer pass(program, parameters);
        auto main = pass.analyze_main();
        auto scope = pass.time_scope(main.predicate);
        auto filter = pass.expression(navigation, &event_schema());
        require_predicate(filter, true);
        return {{std::move(pass.bindings_), std::move(scope), std::move(main), std::move(pass.parameters_)}, std::move(filter)};
    }


    AnalyzedMainQuery SemanticAnalyzer::analyze_main()
    {
        for (std::size_t i = 0; i < input_.bindings.size(); ++i)
            resolve(i);
        auto main = std::make_shared<const AnalyzedExpression>(
            expression(input_.query.predicate, &event_schema()));
        require_predicate(*main, true);
        return {std::move(main)};
    }


    const AnalyzedExpression& SemanticAnalyzer::resolve(std::size_t index)
    {
        auto& binding = bindings_[index];
        if (states_[index] == State::evaluating)
            throw SemanticError(Error::cyclic_binding, "Cyclic binding $" + binding.name, {}, binding.name);
        if (states_[index] == State::unresolved) {
            states_[index] = State::evaluating;
            try {
                costs_.emplace_back();
                binding.expression = expression(input_.bindings[index].expression, nullptr);
                binding_costs_[index] = costs_.back();
                --binding_costs_[index].depth;
                --binding_costs_[index].nodes;
                costs_.pop_back();
            } catch (SemanticError& error) {
                if (error.binding.empty())
                    error.binding = binding.name;
                throw;
            }
            binding.depends_on_events = depends_on_events(binding.expression);
            states_[index] = State::resolved;
        }
        return binding.expression;
    }


    AnalyzedExpression SemanticAnalyzer::expression(const Expression& input, Source source)
    {
        if (input.valueless_by_exception() || !active_.insert(&input).second)
            throw SemanticError(Error::invalid_node, "Invalid or cyclic expression");
        if (input.span.line && active_.size() > 64)
            throw SemanticError(Error::complexity_limit, "Expression dependency depth exceeds 64", {}, {}, input.span);
        costs_.emplace_back();
        try {
            auto result = std::visit([&](const auto& node) { return visit(node, source); }, input);
            // Include references to bindings already analyzed in declaration
            // order as well as forward references. Bound repeated expansion
            // before a tuple or generated statement can grow exponentially.
            auto cost = costs_.back();
            costs_.pop_back();
            if (const auto* ref = std::get_if<BindingRef>(&result.node); ref && ref->index < bindings_.size()) {
                cost = binding_costs_[ref->index];
                ++cost.depth;
                ++cost.nodes;
            }
            if (input.span.line && (cost.depth > 64 || cost.nodes > 65536))
                throw SemanticError(Error::complexity_limit, "Expanded expression exceeds complexity limit", {}, {}, input.span);
            if (!costs_.empty()) {
                auto& parent = costs_.back();
                parent.depth = std::max(parent.depth, cost.depth + 1);
                parent.nodes += cost.nodes;
            }
            active_.erase(&input);
            result.span = input.span;
            if (const auto* ref = std::get_if<BindingRef>(&result.node); ref && ref->index >= bindings_.size()) {
                auto& first = parameters_[ref->index - bindings_.size()].first_use;
                if (!first.line) first = input.span;
            }
            return result;
        } catch (SemanticError& error) {
            if (!error.span.line) error.span = input.span;
            throw;
        }
    }


    AnalyzedExpression SemanticAnalyzer::visit(const Value& value, Source)
    {
        return literal(value);
    }

    AnalyzedExpression SemanticAnalyzer::literal(const Value& value)
    {
        using enum ScalarType;
        constexpr std::array types{null, boolean, integer, real, text, uuid, binary, timestamp, duration, severity,
                                   date, time_of_day, timestamp};
        static_assert(types.size() == std::variant_size_v<Value>);
        if (value.valueless_by_exception())
            throw SemanticError(Error::invalid_node, "Invalid literal");
        if (const auto* level = std::get_if<Severity>(&value); level && !valid_severity(*level))
            throw SemanticError(Error::invalid_node, "Invalid severity literal");
        if (const auto* d = std::get_if<Date>(&value))
            validate(*d);
        if (const auto* t = std::get_if<TimeOfDay>(&value))
            validate(*t);
        if (const auto* local = std::get_if<LocalDateTime>(&value)) {
            validate(local->date);
            validate(local->time);
            if (local->offset_minutes && !valid_utc_offset(*local->offset_minutes))
                throw SemanticError(Error::invalid_offset, "UTC offset must be less than 24 hours in magnitude");
        }
        const auto type = types[value.index()];
        return {value, {type, type == null}};
    }


    AnalyzedExpression SemanticAnalyzer::visit(const Variable& variable, Source)
    {
        const auto key = folded(variable.name);
        if (key == "now")
            return {Builtin::now, {ScalarType::timestamp}};
        const auto found = names_.find(key);
        if (found == names_.end())
            throw SemanticError(Error::undefined_variable, "Undefined variable $" + variable.name, {}, variable.name);
        if (found->second >= bindings_.size())
            return {BindingRef{found->second}, parameters_[found->second - bindings_.size()].type};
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
        const auto index = find_field(*record, field_name(access.field));
        if (!index) {
            const auto name = field_name(access.field);
            throw SemanticError(Error::unknown_field, "Unknown field '" + name + "'", {}, name, access.name_span);
        }
        auto result = record->fields[*index].type;
        result.nullable |= type.nullable;
        if (element) {
            result = collection_of(std::move(result));
            result.nullable = base->type.nullable;
        }
        return {ResolvedField{*index, base}, std::move(result), base->source_id};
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
        return {result, collection_of({event_schema()}), result->source_id};
    }


    AnalyzedExpression SemanticAnalyzer::visit(const Operation& input, Source source)
    {
        AnalyzedOperation op{input.opcode, {}, input.nocase};
        op.operands.reserve(input.operands.size());
        for (const auto& child : input.operands)
            op.operands.push_back(expression(child, source));
        return operation(std::move(op));
    }


    AnalyzedExpression SemanticAnalyzer::visit(const NamedConstant& constant, Source)
    {
        if (const auto level = severity_named(folded(constant.name)))
            return {Value{*level}, {ScalarType::severity}};
        throw SemanticError(Error::unknown_constant, "Unknown constant @" + constant.name, {}, constant.name);
    }


    AnalyzedQuery SemanticAnalyzer::query(const Query& input, std::size_t id)
    {
        AnalyzedQuery result;
        result.source_id = id;
        result.limit = input.limit;
        if (input.predicate) {
            result.predicate = expression(*input.predicate, &event_schema());
            require_predicate(*result.predicate, false);
        }
        for (const auto& key : input.order_by) {
            auto value = expression(key.expression, &event_schema());
            if (key.direction != Direction::ascending && key.direction != Direction::descending)
                throw SemanticError(Error::invalid_ordering, "Invalid ORDER BY direction");
            if (!comparable(value.type))
                throw SemanticError(Error::invalid_ordering, "ORDER BY requires a comparable value, got " +
                                    type_name(value.type), {}, {}, value.span);
            result.order_by.push_back({std::move(value), key.direction});
        }
        return result;
    }


    bool SemanticAnalyzer::depends_on_events(const AnalyzedExpression& value) const
    {
        // Resolution has already classified every referenced binding. A scalar
        // aggregate still depends on its input, even after losing source_id.
        if (const auto* ref = std::get_if<BindingRef>(&value.node))
            return ref->index < bindings_.size() && bindings_[ref->index].depends_on_events;
        const auto dependent = [this](const auto& arg) { return depends_on_events(arg); };
        if (const auto* op = std::get_if<AnalyzedOperation>(&value.node))
            return std::ranges::any_of(op->operands, dependent);
        if (const auto* chain = std::get_if<AnalyzedComparisonChain>(&value.node))
            return std::ranges::any_of(chain->operands, dependent);
        return std::holds_alternative<ResolvedField>(value.node) ||
               std::holds_alternative<AnalyzedSubquery>(value.node);
    }


    TimeScope SemanticAnalyzer::time_scope(const std::shared_ptr<const AnalyzedExpression>& predicate) const
    {
        using enum Opcode;
        TimeScope scope;
        const auto edge = [&](Opcode code, const AnalyzedExpression& left, const AnalyzedExpression& right) {
            const auto direct = [](const AnalyzedExpression& e) {
                const auto* op = std::get_if<AnalyzedOperation>(&e.node);
                return current_time(e) || (op && op->opcode == extract_date && current_time(op->operands.front()));
            };
            const bool time_first = direct(left);
            if (!time_first && !direct(right))
                return;
            const auto& value = time_first ? right : left;
            const auto* type = std::get_if<ScalarType>(&value.type.shape);
            if (!type || (*type != ScalarType::timestamp && *type != ScalarType::date) || depends_on_events(value))
                return;

            // Share the original typed operand even when both adjacent edges use it.
            const bool calendar = *type == ScalarType::date || !current_time(time_first ? left : right);
            const TimeBoundary bound{{predicate, &value}, code == equal || code == less_equal || code == greater_equal,
                                     calendar};
            const bool ascending = code == less || code == less_equal;
            if (code == equal || time_first != ascending)
                scope.lower.push_back(bound);
            if (code == equal || time_first == ascending)
                scope.upper.push_back(bound);
        };
        const auto collect = [&](const auto& self, const AnalyzedExpression& term) -> void {
            if (const auto* op = std::get_if<AnalyzedOperation>(&term.node)) {
                switch (op->opcode) {
                case logical_and:
                    for (const auto& arg : op->operands)
                        self(self, arg);
                    break;
                case equal: case less: case less_equal: case greater: case greater_equal:
                    edge(op->opcode, op->operands[0], op->operands[1]);
                    break;
                default:
                    break;
                }
            } else if (const auto* chain = std::get_if<AnalyzedComparisonChain>(&term.node)) {
                for (std::size_t i = 0; i < chain->operators.size(); ++i)
                    edge(chain->operators[i], chain->operands[i], chain->operands[i + 1]);
            }
        };
        collect(collect, *predicate);
        if (scope.lower.empty())
            throw SemanticError(Error::missing_time_lower_bound,
                                "Main predicate requires a mandatory lower bound on time", {}, "time", predicate->span);
        return scope;
    }

} // namespace logweaver::impl::query
