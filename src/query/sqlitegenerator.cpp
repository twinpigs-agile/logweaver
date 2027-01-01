// File: src/query/sqlitegenerator.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "sqlitegenerator.hpp"
#include "sqlitelayout.hpp"
#include "calendar.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>


namespace logweaver::impl::query {

    namespace {

        using Expr = AnalyzedExpression;
        using Parts = std::vector<std::string>;
        using Error = GenerationErrorCode;
        using enum Opcode;

        using layout::columns;

        void require(bool valid, const char* message)
        {
            if (!valid)
                throw GenerationError(Error::inconsistent_input, message);
        }

        std::string join(const Parts& parts, const std::string& separator = ", ")
        {
            std::string sql;
            for (const auto& part : parts) {
                if (!sql.empty())
                    sql += separator;
                sql += part;
            }
            return sql;
        }

        // Context follows each timestamp through tuples, aliases and reductions.
        // Only sql participates in ordering and absolute comparison. An empty
        // offset selects the execution parameter for calendar projection.
        struct Cell {
            std::string sql;
            std::string offset;

            Cell(std::string value, std::string minutes = {})
                : sql(std::move(value)), offset(std::move(minutes)) {}
            Cell(const char* value) : sql(value) {}
        };
        using Values = std::vector<Cell>;

        Parts expressions(const Values& cells)
        {
            Parts result;
            for (const auto& cell : cells)
                result.push_back(cell.sql);
            return result;
        }

        Cell one(const Values& parts)
        {
            if (parts.size() != 1)
                throw GenerationError(Error::unsupported_shape, "Expected one SQLite value");
            return parts.front();
        }

        std::string scalar(const Values& parts) { return one(parts).sql; }

        std::string tuple_sql(const Values& parts)
        {
            return parts.size() == 1 ? parts.front().sql : "(" + join(expressions(parts)) + ")";
        }

        bool is(const ResultType& type, ScalarType kind)
        {
            const auto* scalar = std::get_if<ScalarType>(&type.shape);
            return scalar && *scalar == kind;
        }

        const ResultType& item_type(const Expr& e)
        {
            if (!e.source_id)
                return e.type;
            const auto* seq = std::get_if<SequenceType>(&e.type.shape);
            require(seq && seq->element, "Missing collection type");
            return *seq->element;
        }

        // A logically real result of FIRST, for example, may still hold an
        // exact integer. Promote before arithmetic, never just to compare.
        std::string as_real(const std::string& value)
        {
            return "CAST(" + value + " AS REAL)";
        }

        std::string comparison(Opcode code)
        {
            switch (code) {
            case equal: return " = ";
            case not_equal: return " <> ";
            case less: return " < ";
            case less_equal: return " <= ";
            case greater: return " > ";
            case greater_equal: return " >= ";
            default: throw GenerationError(Error::inconsistent_input, "Invalid comparison", code);
            }
        }

        // A tuple starts with a presence column (1 or NULL), even for ().
        // Absent components fill their entire subtree. Event records instead
        // have a non-null storage_id that indicates presence.
        std::size_t width(const ResultType& type)
        {
            if (const auto* record = std::get_if<RecordType>(&type.shape))
                return record->fields.size();
            std::size_t result = 1;
            if (const auto* t = std::get_if<TupleType>(&type.shape))
                for (const auto& element : t->elements)
                    result += width(element);
            return result;
        }

        ResultType compatible(const ResultType& a, const ResultType& b)
        {
            auto type = comparison_type(a, b);
            require(type.has_value(), "Incompatible analyzed operands");
            return std::move(*type);
        }

        struct Row {
            std::string event; // Current predicate or sort key.
            std::string item{}; // Aligned collection inside a sequence operation.
            std::optional<std::size_t> source{};
        };

        struct Key {
            std::string sql;
            bool descending{};
        };

        std::string order_by(const std::vector<Key>& keys, bool reverse = false)
        {
            Parts terms;
            for (const auto& key : keys) {
                // Compiler constants (including tuple presence) cannot break
                // ties. Bare integer keys would mean result column numbers.
                if (key.sql == "1" || key.sql == "0")
                    continue;
                terms.push_back(key.sql + (key.descending != reverse ? " DESC" : " ASC"));
            }
            return terms.empty() ? "" : " ORDER BY " + join(terms);
        }

        struct Rows {
            Values values;
            std::string from;
            std::vector<Key> keys;
        };

        // References from later expressions can add fields to an earlier CTE.
        // Finish the SELECT lists only after compiling both predicates.
        struct Definition {
            std::string name;
            Parts projection;
            std::string suffix;
            bool materialized{};

            void include(const std::string& column)
            {
                if (std::ranges::find(projection, column) == projection.end())
                    projection.push_back(column);
            }

            std::string sql() const
            {
                return name + (materialized ? " AS MATERIALIZED (SELECT " : " AS (SELECT ") +
                       join(projection) + suffix + ")";
            }
        };

        struct Selection {
            Definition& input;
            std::vector<Key> keys;
            std::map<Opcode, Definition*> endpoints{};

            // SINGLE only distinguishes zero, one and many. The inner limit
            // also keeps SQLite from flattening length(blob) into a bare
            // aggregate column that retains the original blob.
            std::string table(Opcode consumer) const
            {
                return consumer == single ? "(SELECT * FROM " + input.name + " LIMIT 2)" : input.name;
            }

            std::string column(std::size_t index, bool size_only)
            {
                if (size_only) {
                    input.include("length(blob) AS attachment_size");
                    return "attachment_size";
                }
                input.include(columns[index]);
                return columns[index];
            }
        };

        class Compiler {
        public:
            Compiler(const AnalyzedProgram& program, const QueryContext& context)
                : program_(program), now_(context.now), offset_(context.utc_offset_minutes) {}

            GeneratedQuery generate(const DeliveryContext&, const Expr* navigation);

        private:
            std::string alias() { return "q" + std::to_string(++next_); }
            void resolve_literals(const Expr* navigation);
            std::string parameter(const Value&);
            std::string limit(std::uint64_t);
            std::string execution_offset();
            std::string component(const Cell&, bool date);
            Values project(const Values&, const ResultType&, const ResultType&, bool nocase);
            std::string compare(Opcode, const Values&, const ResultType&, const Values&, const ResultType&, bool nocase);
            std::optional<std::int64_t> constant_day(const Expr&) const;
            std::string threshold(std::int64_t, bool lower);
            std::string date_edge(Opcode, const Expr&, const Expr&, const Row&);
            std::string scope(const std::string& event, const std::string& upper);
            const Expr& binding(BindingRef) const;
            const Expr& resolve(const Expr&) const;
            Cell shared_scalar(const Expr&);
            const AnalyzedQuery& source(const Expr&) const;
            const AnalyzedOperation* list_items(const Expr&) const;
            const Expr* list_endpoint(const AnalyzedOperation&) const;
            Selection& selection(const AnalyzedQuery&);
            Rows rows(Opcode, const Expr&, const Row&, const ResultType* target = nullptr,
                      bool presence_only = false, bool nocase = false);
            std::string field(const Expr&, const Row&, std::size_t, bool size_only = false);
            std::string endpoint(Selection&, Opcode, const std::string&);
            std::string binary_length(const Expr&, const Row&);
            Values reduce(Opcode, const Expr&, const Row&, bool presence_only = false);
            std::string tuple_presence(const Expr&, const Row&);
            Values value(const Expr&, const Row&);
            Values operation(const AnalyzedOperation&, const ResultType&, const Row&);
            std::string chain(const AnalyzedComparisonChain&, const Row&);

            const AnalyzedProgram& program_;
            Parameters parameters_;
            Timestamp now_;
            std::string now_parameter_;
            std::string horizon_;
            calendar::Offset offset_;
            std::string offset_parameter_;
            struct DayBoundary {
                calendar::Cut::Kind kind;
                std::string parameter;
            };
            std::map<std::int64_t, DayBoundary> cuts_;
            std::map<const LocalDateTime*, Timestamp> instants_;
            Parts bounds_;
            Parts date_bounds_;
            std::deque<Definition> definitions_; // Stable references as dependencies are added.
            std::size_t next_{};
            std::map<const Expr*, Cell> shared_;
            std::map<std::size_t, Selection> selections_;
            GeneratedQuery output_;
        };


        // Common types determine the layout. Keep each numeric leaf in its
        // original storage class for comparison, membership and selection.
        Values Compiler::project(const Values& values, const ResultType& from, const ResultType& to, bool nocase)
        {
            Values output;
            std::size_t index{};
            const auto append = [&](auto&& self, const ResultType& input, const ResultType& target) -> void {
                require(index < values.size(), "Missing value component");
                if (is(input, ScalarType::null)) {
                    output.insert(output.end(), width(target), values[index++]);
                } else if (nocase && is(target, ScalarType::text)) {
                    output.push_back("lower(" + values[index++].sql + ")");
                } else if (is(input, ScalarType::timestamp) &&
                           (is(target, ScalarType::date) || is(target, ScalarType::time_of_day))) {
                    output.push_back(component(values[index++], is(target, ScalarType::date)));
                } else if (const auto* t = std::get_if<TupleType>(&input.shape)) {
                    const auto* tuple_type = std::get_if<TupleType>(&target.shape);
                    require(tuple_type && tuple_type->elements.size() == t->elements.size(), "Invalid tuple shape");
                    const auto& elements = tuple_type->elements;
                    output.push_back(values[index++]);
                    for (std::size_t i = 0; i < elements.size(); ++i)
                        self(self, t->elements[i], elements[i]);
                } else {
                    const auto count = width(input);
                    require(count <= values.size() - index, "Incomplete record");
                    for (std::size_t i = 0; i < count; ++i)
                        output.push_back(values[index++]);
                }
            };
            append(append, from, to);
            require(index == values.size(), "Unexpected value component");
            return output;
        }

        std::string Compiler::compare(Opcode op, const Values& left, const ResultType& a,
                            const Values& right, const ResultType& b, bool nocase)
        {
            const auto type = compatible(a, b);
            const auto lhs = project(left, a, type, nocase);
            const auto rhs = project(right, b, type, nocase);
            return "(" + tuple_sql(lhs) + comparison(op) + tuple_sql(rhs) + ")";
        }

        // Resolve literals even in expressions that SQL lowering can fold
        // away, such as IS NOT NULL or the count of a literal list.
        void Compiler::resolve_literals(const Expr* navigation)
        {
            std::set<const AnalyzedQuery*> seen;
            const auto visit = [&](auto&& self, const Expr& e) -> void {
                if (const auto* v = std::get_if<Value>(&e.node)) {
                    if (const auto* local = std::get_if<LocalDateTime>(v)) {
                        try {
                            instants_.emplace(local, offset_.resolve(*local));
                        } catch (GenerationError& error) {
                            error.span = e.span;
                            throw;
                        }
                    }
                } else if (const auto* f = std::get_if<ResolvedField>(&e.node)) {
                    if (f->source)
                        self(self, *f->source);
                } else if (const auto* op = std::get_if<AnalyzedOperation>(&e.node)) {
                    for (const auto& arg : op->operands)
                        self(self, arg);
                } else if (const auto* chain = std::get_if<AnalyzedComparisonChain>(&e.node)) {
                    for (const auto& arg : chain->operands)
                        self(self, arg);
                } else if (const auto* q = std::get_if<AnalyzedSubquery>(&e.node)) {
                    if (*q && seen.insert(q->get()).second) {
                        if ((*q)->predicate)
                            self(self, *(*q)->predicate);
                        for (const auto& order : (*q)->order_by)
                            self(self, order.expression);
                    }
                }
            };
            for (const auto& binding : program_.bindings)
                visit(visit, binding.expression);
            visit(visit, *program_.query.predicate);
            if (navigation)
                visit(visit, *navigation);
        }

        std::string Compiler::parameter(const Value& v)
        {
            if (const auto* real = std::get_if<double>(&v); real && !std::isfinite(*real))
                throw GenerationError(Error::unrepresentable_parameter, "Expected a finite real parameter");
            if (output_.parameters.size() >= 32766)
                throw GenerationError(Error::backend_limit, "Too many SQLite parameters");
            if (const auto* wall = std::get_if<LocalDateTime>(&v))
                output_.parameters.emplace_back(instants_.at(wall));
            else
                output_.parameters.push_back(v);
            return "?" + std::to_string(output_.parameters.size());
        }

        std::string Compiler::limit(std::uint64_t count)
        {
            if (count > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
                throw GenerationError(Error::unrepresentable_limit, "SQLite LIMIT exceeds INT64_MAX");
            return " LIMIT " + parameter(static_cast<std::int64_t>(count));
        }

        std::string Compiler::execution_offset()
        {
            if (offset_parameter_.empty())
                offset_parameter_ = parameter(offset_.minutes());
            return offset_parameter_;
        }

        std::string Compiler::component(const Cell& value, bool date)
        {
            const auto minutes = value.offset.empty() ? execution_offset() : value.offset;
            return (date ? "lw_date(" : "lw_tod(") + value.sql + ", " + minutes + ")";
        }

        std::optional<std::int64_t> Compiler::constant_day(const Expr& input) const
        {
            const auto& e = resolve(input);
            if (const auto* op = std::get_if<AnalyzedOperation>(&e.node); op && op->opcode == extract_date)
                return constant_day(op->operands.front());
            if (std::holds_alternative<Builtin>(e.node))
                return offset_.local(now_).day;
            if (const auto* literal = std::get_if<Value>(&e.node)) {
                if (const auto* d = std::get_if<Date>(literal))
                    return calendar::number(*d);
                if (const auto* t = std::get_if<Timestamp>(literal))
                    return offset_.local(*t).day;
                if (const auto* wall = std::get_if<LocalDateTime>(literal))
                    return offset_.local(instants_.at(wall)).day;
            }
            return {};
        }

        // A threshold is used only with the non-null event time column.
        std::string Compiler::threshold(std::int64_t day, bool lower)
        {
            auto [it, inserted] = cuts_.try_emplace(day);
            if (inserted) {
                const auto cut = offset_.cut(day);
                it->second.kind = cut.kind;
                if (cut.kind == calendar::Cut::finite)
                    it->second.parameter = parameter(cut.instant);
            }
            const auto& boundary = it->second;
            if (boundary.kind != calendar::Cut::finite)
                return (boundary.kind == calendar::Cut::before) == lower ? "IS NOT NULL" : "IS NULL";
            return (lower ? ">= " : "< ") + boundary.parameter;
        }

        std::string Compiler::date_edge(Opcode code, const Expr& left, const Expr& right, const Row& row)
        {
            const auto direct = [](const Expr& e) {
                const auto* op = std::get_if<AnalyzedOperation>(&e.node);
                const auto& base = op && op->opcode == extract_date ? op->operands.front() : e;
                const auto* f = std::get_if<ResolvedField>(&base.node);
                return f && !f->source && f->index == static_cast<std::size_t>(Field::time);
            };
            if (!is(left.type, ScalarType::date) && !is(right.type, ScalarType::date))
                return {};
            const bool reverse = !direct(left);
            if (reverse && !direct(right))
                return {};
            const auto day = constant_day(reverse ? left : right);
            if (!day)
                return {};
            const auto test = [&](bool lower, bool next) {
                return row.event + ".utc_ns " + threshold(*day + next, lower);
            };
            if (code == equal || code == not_equal) {
                const auto begin = test(true, false);
                const auto end = test(false, true);
                return (code == equal ? "(" : "(NOT (") + begin + " AND " + end + (code == equal ? ")" : "))");
            }
            const bool lower = (code == greater || code == greater_equal) != reverse;
            const bool inclusive = code == greater_equal || code == less_equal;
            return "(" + test(lower, lower != inclusive) + ")";
        }

        std::string Compiler::scope(const std::string& event, const std::string& upper)
        {
            std::string sql = event + ".ingestion_id <= " + upper;
            for (const auto& bound : bounds_)
                sql += " AND " + event + ".utc_ns " + bound;
            for (const auto& bound : date_bounds_)
                sql += " AND " + component(event + ".utc_ns", true) + " " + bound;
            return sql;
        }

        const Expr& Compiler::binding(BindingRef ref) const
        {
            if (ref.index >= program_.bindings.size()) {
                const auto index = ref.index - program_.bindings.size();
                require(parameters_ && index < program_.parameters.size(), "Unknown analyzed binding slot");
                return parameters_->at(index);
            }
            return program_.bindings[ref.index].expression;
        }

        const Expr& Compiler::resolve(const Expr& value) const
        {
            const auto* current = &value;
            std::size_t remaining = program_.bindings.size() + program_.parameters.size();
            while (const auto* ref = std::get_if<BindingRef>(&current->node)) {
                require(remaining-- != 0, "Cyclic analyzed binding");
                current = &binding(*ref);
            }
            return *current;
        }

        // Only independent bounds and scalar bindings can enter this cache.
        Cell Compiler::shared_scalar(const Expr& input)
        {
            const auto& e = resolve(input);
            if (const auto it = shared_.find(&e); it != shared_.end())
                return it->second;
            auto sql = one(value(e, {}));
            if (!std::holds_alternative<Value>(e.node) && !std::holds_alternative<Builtin>(e.node)) {
                const auto name = alias();
                Parts projection{sql.sql + " AS v"};
                sql.sql = "(SELECT v FROM " + name + ")";
                if (!sql.offset.empty()) {
                    projection.push_back(sql.offset + " AS minutes");
                    sql.offset = "(SELECT minutes FROM " + name + ")";
                }
                definitions_.push_back({name, std::move(projection), {}, true});
            }
            shared_.emplace(&e, sql);
            return sql;
        }

        GeneratedQuery Compiler::generate(const DeliveryContext& delivery, const Expr* navigation)
        {
            require(program_.query.predicate && !program_.time_scope.lower.empty(), "Incomplete program");
            require(columns.size() + 1 == event_schema().fields.size(), "Event schema mismatch");
            bool descending{};
            std::optional<std::int64_t> position;
            if (const auto* page = std::get_if<HistoricalPage>(&delivery.page)) {
                position = page->position;
                descending = page->direction == Direction::descending;
                if (page->watermark < 0 || (position && (*position < 0 || *position > page->watermark)) ||
                    (!descending && page->direction != Direction::ascending))
                    throw GenerationError(Error::invalid_delivery, "Invalid historical coordinates");
                horizon_ = parameter(page->watermark);
            } else {
                const auto& interval = std::get<IncrementalPage>(delivery.page);
                position = interval.continuation.value_or(interval.acknowledged);
                if (interval.acknowledged < 0 || *position < interval.acknowledged || *position > interval.upper)
                    throw GenerationError(Error::invalid_delivery, "Invalid incremental interval");
                horizon_ = parameter(interval.upper);
            }
            if (!delivery.limit)
                throw GenerationError(Error::invalid_delivery, "Page size must be positive");

            parameters_ = delivery.parameters;
            if (parameters_ ? !parameters_->matches(program_) : !program_.parameters.empty())
                throw GenerationError(Error::parameter_mismatch, "Missing or incompatible external parameter set");
            resolve_literals(navigation);
            const auto collect = [&](const auto& bounds, const std::string& sign) {
                for (const auto& bound : bounds) {
                    require(bound.value && (is(bound.value->type, ScalarType::timestamp) ||
                            (bound.calendar && is(bound.value->type, ScalarType::date))), "Invalid time bound");
                    const auto& expr = *bound.value;
                    const auto op = sign + (bound.inclusive ? "= " : " ");
                    if (!bound.calendar) {
                        bounds_.push_back(op + shared_scalar(expr).sql);
                        continue;
                    }
                    if (const auto day = constant_day(expr)) {
                        const bool lower = sign == ">";
                        bounds_.push_back(threshold(*day + (lower != bound.inclusive), lower));
                        continue;
                    }
                    const auto rhs = shared_scalar(expr);
                    date_bounds_.push_back(op + (is(expr.type, ScalarType::date) ? rhs.sql : component(rhs, true)));
                }
            };
            collect(program_.time_scope.lower, ">");
            collect(program_.time_scope.upper, "<");
            // Two upper bounds can make SQLite restart every backward
            // page at H. P is in [0,H], so P-1 is representable even at
            // zero. Keep H unchanged for all nested event sources.
            const auto upper = descending && position
                ? "min(" + horizon_ + ", " + parameter(*position) + " - 1)" : horizon_;
            std::string sql = "SELECT m.ingestion_id, m.utc_ns FROM events AS m WHERE " + scope("m", upper);
            if (position && !descending)
                sql += " AND m.ingestion_id > " + parameter(*position);
            for (const auto* predicate : {program_.query.predicate.get(), navigation}) {
                if (!predicate)
                    continue;
                require(is(predicate->type, ScalarType::boolean), "Expected an analyzed Boolean predicate");
                sql += " AND (" + scalar(value(*predicate, {"m"})) + ")";
            }
            sql += descending ? " ORDER BY m.ingestion_id DESC" : " ORDER BY m.ingestion_id ASC";
            sql += limit(delivery.limit);
            if (!definitions_.empty()) {
                Parts definitions;
                for (const auto& definition : definitions_)
                    definitions.push_back(definition.sql());
                sql = "WITH " + join(definitions) + " " + sql;
            }
            output_.sql = std::move(sql);
            return std::move(output_);
        }

        // Follow the already resolved collection identity, including through
        // projections. Membership's independent right input never supplies it.
        const AnalyzedQuery& Compiler::source(const Expr& input) const
        {
            const auto& e = resolve(input);
            if (const auto* nested = std::get_if<AnalyzedSubquery>(&e.node)) {
                require(*nested && (*nested)->source_id == e.source_id, "Missing nested selection");
                return **nested;
            }
            if (const auto* field = std::get_if<ResolvedField>(&e.node); field && field->source)
                return source(*field->source);
            const auto find = [&](const auto& operands) -> const AnalyzedQuery& {
                for (const auto& arg : operands)
                    if (arg.source_id == e.source_id)
                        return source(arg);
                throw GenerationError(Error::inconsistent_input, "No aligned source");
            };
            if (const auto* op = std::get_if<AnalyzedOperation>(&e.node))
                return find(op->operands);
            if (const auto* chain = std::get_if<AnalyzedComparisonChain>(&e.node))
                return find(chain->operands);
            throw GenerationError(Error::inconsistent_input, "Unknown collection");
        }

        Selection& Compiler::selection(const AnalyzedQuery& q)
        {
            if (const auto it = selections_.find(q.source_id); it != selections_.end())
                return it->second;
            Definition input{alias(), {"ingestion_id"}, {}};
            const auto event = alias();
            std::vector<Key> ordering;
            for (const auto& sort : q.order_by) {
                const auto keys = value(sort.expression, {event});
                for (const auto& part : keys) {
                    const auto key = "k" + std::to_string(ordering.size());
                    ordering.push_back({key, sort.direction == Direction::descending});
                    input.projection.push_back(part.sql + " AS " + key);
                }
            }
            ordering.push_back({"ingestion_id"});
            auto& sql = input.suffix;
            sql = " FROM events AS " + event + " WHERE " + scope(event, horizon_);
            if (q.predicate)
                sql += " AND (" + scalar(value(*q.predicate, {event})) + ")";
            // Only a logical limit needs ordering before field derivation.
            // FIRST/LAST explicitly order their own consumption of the CTE.
            if (q.limit) {
                sql += order_by(ordering);
                sql += limit(*q.limit);
            }
            auto& cte = definitions_.emplace_back(std::move(input));
            return selections_.emplace(q.source_id, Selection{cte, std::move(ordering)}).first->second;
        }

        // An explicit list has structural positions even if its elements
        // are computed. Resolve list-valued FIRST/LAST/SINGLE without turning
        // a list into text or relying on a multirow scalar subquery.
        const AnalyzedOperation* Compiler::list_items(const Expr& input) const
        {
            const auto& e = resolve(input);
            if (is(item_type(e), ScalarType::null))
                return nullptr;
            const auto* op = std::get_if<AnalyzedOperation>(&e.node);
            if (op && op->opcode == list)
                return op;
            if (op && (op->opcode == first || op->opcode == last || op->opcode == single) &&
                !op->operands.empty() && !op->operands.front().source_id) {
                const auto* selected = list_endpoint(*op);
                return selected ? list_items(*selected) : nullptr;
            }
            throw GenerationError(Error::unsupported_shape, "Cannot project a dynamic list into a SQLite cell", {}, e.span);
        }

        const Expr* Compiler::list_endpoint(const AnalyzedOperation& op) const
        {
            const auto* items = list_items(op.operands.front());
            if (!items || items->operands.empty() || (op.opcode == single && items->operands.size() != 1))
                return nullptr;
            return op.opcode == last ? &items->operands.back() : &items->operands.front();
        }

        Rows Compiler::rows(Opcode consumer, const Expr& input, const Row& row, const ResultType* target,
                            bool presence_only, bool nocase)
        {
            const auto& e = resolve(input);
            const auto& element = *std::get<SequenceType>(e.type.shape).element;
            const auto& type = target ? *target : element;
            const auto name = alias();
            if (e.source_id) {
                const auto& q = selection(source(e));
                auto keys = q.keys;
                for (auto& key : keys)
                    key.sql = name + "." + key.sql;
                // A lifted tuple constructor produces a present tuple per event.
                Values values{"1"};
                if (!presence_only)
                    values = project(value(e, {row.event, name, e.source_id}), element, type, nocase);
                return {std::move(values), " FROM " + q.table(consumer) + " AS " + name, std::move(keys)};
            }

            const auto* op = list_items(e);
            require(op != nullptr, "Missing list");
            // Name the VALUES columns explicitly. Keeping this CTE local to
            // the derived table allows a list to reference the enclosing row.
            const auto size = presence_only ? 1 : width(type);
            std::vector<Values> items;
            std::vector<bool> contextual(size);
            for (const auto& arg : op->operands) {
                auto& item = items.emplace_back(presence_only ? Values{tuple_presence(arg, row)} :
                    project(value(arg, row), item_type(arg), type, nocase));
                require(item.size() == size, "Unexpected list width");
                // Membership has already projected its operands. Reductions
                // must also select the context of the winning list element.
                if (!target)
                    for (std::size_t i = 0; i < size; ++i)
                        if (!item[i].offset.empty())
                            contextual[i] = true;
            }
            Parts names{"ordinal"}, entries;
            Values values;
            for (std::size_t i = 0; i < size; ++i) {
                names.push_back("v" + std::to_string(i));
                auto& cell = values.emplace_back(name + "." + names.back());
                if (contextual[i]) {
                    names.push_back("z" + std::to_string(i));
                    cell.offset = name + "." + names.back();
                }
            }
            for (const auto& item : items) {
                Parts fields{std::to_string(entries.size())};
                for (std::size_t i = 0; i < size; ++i) {
                    fields.push_back(item[i].sql);
                    if (contextual[i])
                        fields.push_back(item[i].offset.empty() ? execution_offset() : item[i].offset);
                }
                entries.push_back("(" + join(fields) + ")");
            }
            const bool empty = entries.empty();
            if (empty)
                entries.push_back("(0, " + join(Parts(size, "NULL")) + ")");
            const auto table = alias();
            auto sql = " FROM (WITH " + table + "(" + join(names) + ") AS (VALUES " + join(entries) +
                       ") SELECT * FROM " + table + (empty ? " WHERE 0" : "") + ") AS " + name;
            return {std::move(values), std::move(sql), {{name + ".ordinal"}}};
        }

        // Return 1 for a present tuple and NULL for an absent tuple. Do not
        // compile data columns when only the existence of the tuple matters.
        std::string Compiler::tuple_presence(const Expr& arg, const Row& row)
        {
            if (!item_type(arg).nullable)
                return "1";
            if (is(item_type(arg), ScalarType::null))
                return "NULL";
            const auto* op = std::get_if<AnalyzedOperation>(&resolve(arg).node);
            require(op && !op->operands.empty(), "Unknown nullable tuple origin");
            return scalar(reduce(op->opcode, op->operands.front(), row, true));
        }

        Values Compiler::reduce(Opcode op, const Expr& arg, const Row& row, bool presence_only)
        {
            const auto& element = *std::get<SequenceType>(arg.type.shape).element;
            const auto* items = arg.source_id ? nullptr : list_items(arg);
            if (!arg.source_id && !items) {
                if (op == exists || op == count)
                    return {"0"};
                return Values(presence_only ? 1 : width(element), "NULL");
            }
            if (op == exists || op == count) {
                // Neither operation observes the calculated element. Avoid
                // generating an unused projection or orphan parameters.
                if (!arg.source_id) {
                    const auto size = items->operands.size();
                    return {op == exists ? parameter(size != 0) : parameter(static_cast<std::int64_t>(size))};
                }
                const auto& name = selection(source(arg)).input.name;
                return {op == exists ? "EXISTS (SELECT 1 FROM " + name + ")" :
                                       "(SELECT count(*) FROM " + name + ")"};
            }
            auto seq = rows(op, arg, row, nullptr, presence_only);
            if (op == sum || op == avg || ((op == min || op == max) &&
                                           std::holds_alternative<ScalarType>(element.shape) && seq.values.front().offset.empty())) {
                const std::string function = op == sum ? "sum" : op == avg ? "avg" : op == min ? "min" : "max";
                auto input = scalar(seq.values);
                if ((op == sum || op == avg) && is(element, ScalarType::real))
                    input = as_real(input);
                return {"(SELECT " + function + "(" + input + ")" + seq.from + ")"};
            }

            std::string suffix = seq.from;
            if (op == min || op == max) {
                // The leading column tracks tuple presence separately from its fields.
                suffix += " WHERE " + seq.values.front().sql + " IS NOT NULL";
                std::vector<Key> keys;
                for (const auto& part : seq.values)
                    keys.push_back({part.sql, op == max});
                keys.insert(keys.end(), seq.keys.begin(), seq.keys.end());
                suffix += order_by(keys) + " LIMIT 1";
            } else if (op != single) {
                suffix += order_by(seq.keys, op == last) + " LIMIT 1";
            }
            const auto select = [&](std::string& part) {
                if (op == single)
                    part = "CASE WHEN count(*) = 1 THEN " + part + " END";
                part = "(SELECT " + part + suffix + ")";
            };
            for (auto& cell : seq.values) {
                select(cell.sql);
                if (!cell.offset.empty())
                    select(cell.offset);
            }
            return std::move(seq.values);
        }


        std::string Compiler::endpoint(Selection& q, Opcode op, const std::string& column)
        {
            if (op == single)
                return "(SELECT CASE WHEN count(*) = 1 THEN " + column + " END FROM " + q.table(op) + ")";
            require(op == first || op == last, "Invalid record reduction");
            auto [it, inserted] = q.endpoints.try_emplace(op);
            if (inserted) {
                auto suffix = " FROM " + q.input.name + order_by(q.keys, op == last) + " LIMIT 1";
                definitions_.push_back({alias(), {}, std::move(suffix), true});
                it->second = &definitions_.back();
            }
            auto& end = *it->second;
            end.include(column);
            return "(SELECT " + column + " FROM " + end.name + ")";
        }

        std::string Compiler::field(const Expr& input, const Row& row, std::size_t index, bool size_only)
        {
            const auto& e = resolve(input);
            if (e.source_id) {
                require(row.source == e.source_id, "Unaligned field projection");
                return row.item + "." + selection(source(e)).column(index, size_only);
            }
            if (is(e.type, ScalarType::null))
                return "NULL";
            const auto* op = std::get_if<AnalyzedOperation>(&e.node);
            require(op && !op->operands.empty(), "Expected a record reduction");
            const auto& seq = op->operands.front();
            if (!seq.source_id) {
                const auto* selected = list_endpoint(*op);
                return selected ? field(*selected, row, index, size_only) : "NULL";
            }
            auto& q = selection(source(seq));
            return endpoint(q, op->opcode, q.column(index, size_only));
        }

        // Compute the size at the event table for both FIRST(events).blob
        // and FIRST(events.blob), including aliases of the binary value.
        std::string Compiler::binary_length(const Expr& input, const Row& row)
        {
            const auto& e = resolve(input);
            if (const auto* f = std::get_if<ResolvedField>(&e.node); f && f->source)
                return field(*f->source, row, f->index, true);
            if (const auto* op = std::get_if<AnalyzedOperation>(&e.node);
                op && (op->opcode == first || op->opcode == last || op->opcode == single)) {
                const auto& seq = resolve(op->operands.front());
                if (!seq.source_id) {
                    const auto* selected = list_endpoint(*op);
                    return selected ? binary_length(*selected, row) : "NULL";
                }
                if (const auto* f = std::get_if<ResolvedField>(&seq.node)) {
                    auto& q = selection(source(seq));
                    return endpoint(q, op->opcode, q.column(f->index, true));
                }
            }
            return "length(" + scalar(value(input, row)) + ")";
        }

        Cell local_time(const std::string& instant, const std::string& minutes)
        {
            return {"CASE WHEN " + minutes + " IS NOT NULL THEN " + instant + " END", minutes};
        }

        Values Compiler::value(const Expr& e, const Row& row) try
        {
            if (const auto it = shared_.find(&e); it != shared_.end())
                return {it->second};
            if (const auto* literal = std::get_if<Value>(&e.node))
                return {parameter(*literal)};
            if (std::holds_alternative<Builtin>(e.node)) {
                if (now_parameter_.empty())
                    now_parameter_ = parameter(now_);
                return {now_parameter_};
            }
            if (const auto* ref = std::get_if<BindingRef>(&e.node)) {
                const auto& target = binding(*ref);
                if (std::holds_alternative<ScalarType>(target.type.shape))
                    return {shared_scalar(target)};
                return value(resolve(target), row);
            }
            if (const auto* field = std::get_if<ResolvedField>(&e.node)) {
                const auto read = [&](std::size_t index) {
                    require(index < columns.size(), "Invalid field slot");
                    if (field->source)
                        return this->field(*field->source, row, index);
                    require(!row.event.empty(), "Field outside an event scope");
                    return row.event + "." + columns[index];
                };
                if (field->index == layout::slot(Field::local_time))
                    return {local_time(read(layout::slot(Field::time)), read(layout::slot(Field::utc_offset)))};
                return {read(field->index)};
            }
            if (std::holds_alternative<AnalyzedSubquery>(e.node)) {
                require(row.source && row.source == e.source_id, "Unaligned event projection");
                Values record;
                for (std::size_t i = 0; i < columns.size(); ++i)
                    record.push_back(field(e, row, i));
                record.push_back(local_time(record[layout::slot(Field::time)].sql,
                                            record[layout::slot(Field::utc_offset)].sql));
                return record;
            }
            if (const auto* c = std::get_if<AnalyzedComparisonChain>(&e.node))
                return {chain(*c, row)};
            if (const auto* op = std::get_if<AnalyzedOperation>(&e.node))
                return operation(*op, item_type(e), row);
            throw GenerationError(Error::inconsistent_input, "Unknown expression node");
        } catch (GenerationError& error) {
            if (!error.span.line) error.span = e.span;
            throw;
        }

        std::string Compiler::chain(const AnalyzedComparisonChain& chain, const Row& row)
        {
            require(!chain.operators.empty() && chain.operands.size() == chain.operators.size() + 1,
                    "Invalid analyzed chain");
            Parts comparisons, computed;
            Values prior;
            const auto name = alias();
            Parts edges;
            for (std::size_t i = 0; i < chain.operators.size(); ++i)
                edges.push_back(date_edge(chain.operators[i], chain.operands[i], chain.operands[i + 1], row));
            for (std::size_t i = 0; i < chain.operands.size(); ++i) {
                const auto& operand = chain.operands[i];
                const bool need_left = i && edges[i - 1].empty();
                const bool need_right = i < edges.size() && edges[i].empty();
                auto current = need_left || need_right ? value(operand, row) : Values{};
                // Only calculated interior operands need a local SQL name.
                if (i && i < chain.operators.size() &&
                    (std::holds_alternative<AnalyzedOperation>(operand.node) ||
                     std::holds_alternative<AnalyzedComparisonChain>(operand.node) ||
                     (std::holds_alternative<ResolvedField>(operand.node) &&
                      std::get<ResolvedField>(operand.node).source))) {
                    const auto save = [&](std::string& part) {
                        const auto column = "v" + std::to_string(computed.size());
                        computed.push_back(part + " AS " + column);
                        part = name + "." + column;
                    };
                    for (auto& cell : current) {
                        save(cell.sql);
                        if (!cell.offset.empty())
                            save(cell.offset);
                    }
                }
                if (need_left)
                    comparisons.push_back(compare(chain.operators[i - 1], prior, item_type(chain.operands[i - 1]),
                                                  current, item_type(operand), chain.nocase));
                else if (i)
                    comparisons.push_back(edges[i - 1]);
                prior = std::move(current);
            }
            auto result = "(" + join(comparisons, " AND ") + ")";
            if (computed.empty())
                return result;
            return "(SELECT " + result + " FROM (SELECT " + join(computed) + " LIMIT 1) AS " + name + ")";
        }

        Values Compiler::operation(const AnalyzedOperation& op, const ResultType& result, const Row& row)
        {
            const auto code = op.opcode;
            const auto& args = op.operands;
            if (code == tuple) {
                Values parts{"1"};
                for (const auto& arg : args) {
                    auto item = value(arg, row);
                    parts.insert(parts.end(), item.begin(), item.end());
                }
                return parts;
            }
            if (code == list)
                throw GenerationError(Error::unsupported_shape, "A nested list has no scalar SQLite cell", code);
            require(!args.empty(), "Missing operation operands");
            const auto& a = args.front();
            const auto& input = item_type(a);
            if (code == exists || (code >= count && code <= single))
                return reduce(code, a, row);
            if (code == length && is(input, ScalarType::binary))
                return {binary_length(a, row)};
            if (code == length && std::holds_alternative<SequenceType>(input.shape)) {
                const auto* items = list_items(a);
                return {items ? parameter(static_cast<std::int64_t>(items->operands.size())) : "NULL"};
            }
            if (code == is_null || code == is_not_null) {
                if (!input.nullable)
                    return {code == is_null ? "0" : "1"};
                if (std::holds_alternative<SequenceType>(input.shape))
                    return {parameter((list_items(a) == nullptr) == (code == is_null))};
                if (std::holds_alternative<TupleType>(input.shape))
                    return {"(" + tuple_presence(a, row) + (code == is_null ? " IS NULL)" : " IS NOT NULL)")};
                if (is(input, ScalarType::binary))
                    return {"(" + binary_length(a, row) + (code == is_null ? " IS NULL)" : " IS NOT NULL)")};
                const auto component = std::holds_alternative<RecordType>(input.shape) ?
                    field(a, row, 0) : scalar(value(a, row));
                return {"(" + component + (code == is_null ? " IS NULL)" : " IS NOT NULL)")};
            }
            if (code == in || code == not_in) {
                require(args.size() == 2, "Missing membership candidates");
                if (!args[1].source_id && !list_items(args[1]))
                    return {"NULL"};
                const auto& element = *std::get<SequenceType>(args[1].type.shape).element;
                const auto type = compatible(input, element);
                const auto probe = project(value(a, row), input, type, op.nocase);
                const auto candidates = rows(code, args[1], row, &type, false, op.nocase);
                return {"(" + tuple_sql(probe) + (code == in ? " IN (SELECT " : " NOT IN (SELECT ") +
                        join(expressions(candidates.values)) + candidates.from + "))"};
            }
            if (code >= equal && code <= greater_equal) {
                require(args.size() == 2, "Missing comparison operand");
                if (auto edge = date_edge(code, a, args[1], row); !edge.empty())
                    return {std::move(edge)};
                const auto left = value(a, row);
                return {compare(code, left, input, value(args[1], row), item_type(args[1]), op.nocase)};
            }

            if (code == extract_date || code == extract_tod)
                return {component(one(value(a, row)), code == extract_date)};
            Parts parts;
            std::string minutes;
            for (const auto& arg : args) {
                auto cell = one(value(arg, row));
                if (is(result, ScalarType::timestamp) && !cell.offset.empty())
                    minutes = std::move(cell.offset);
                parts.push_back(std::move(cell.sql));
            }
            if (op.nocase)
                for (auto& part : parts)
                    part = "lower(" + part + ")";
            const auto& x = parts.front();
            const auto& y = parts.back();
            const bool real = is(result, ScalarType::real);
            const auto call = [&](const std::string& name) { return name + "(" + join(parts) + ")"; };
            switch (code) {
            case logical_and: return {"(" + join(parts, " AND ") + ")"};
            case logical_or: return {"(" + join(parts, " OR ") + ")"};
            case logical_not: return {"(NOT " + x + ")"};
            case add: case subtract: case multiply: {
                const auto sign = code == add ? " + " : code == subtract ? " - " : " * ";
                if (real)
                    return {"lw_real(" + as_real(x) + sign + y + ")"};
                return {Cell{"lw_integer(" + x + sign + y + ")", std::move(minutes)}};
            }
            case divide: return {"lw_real(" + as_real(x) + " / " + y + ")"};
            case positive: return {x};
            case bit_not: return {"(~" + x + ")"};
            case bit_and: return {"(" + x + " & " + y + ")"};
            case bit_or: return {"(" + x + " | " + y + ")"};
            case bit_xor: return {call("lw_xor")};
            case shift_left: case shift_right:
                return {"(" + x + (code == shift_left ? " << " : " >> ") + "lw_shift_count(" + y + "))"};
            case modulo: return {"(" + x + " % " + y + ")"};
            case negate: return {real ? "(-" + as_real(x) + ")" : "lw_integer(-" + x + ")"};
            case Opcode::abs:
                return {real ? "abs(" + as_real(x) + ")" : "abs(nullif(" + x + ", -9223372036854775808))"};
            case Opcode::round:
                if (real)
                    return {call("round")};
                if (parts.size() == 1)
                    return {x};
                return {"(CASE WHEN " + y + " IS NOT NULL THEN " + x + " END)"};
            case Opcode::ceil: return {real ? call("lw_ceil") : x};
            case Opcode::floor: return {real ? call("lw_floor") : x};
            case Opcode::sqrt: return {call("lw_sqrt")};
            case power: return {call("lw_power")};
            case concat: return {"(" + join(parts, " || ") + ")"};
            case lower: return {call("lower")};
            case upper: return {call("upper")};
            case trim: return {call("trim")};
            case substring: return {call("lw_substring")};
            case like: return {call("lw_like")};
            case length: return {call("lw_length")};
            case contains: case starts_with:
                return {"(instr(" + x + ", " + y + (code == contains ? ") > 0)" : ") = 1)")};
            case ends_with:
                return {"(substr(CAST(" + x + " AS BLOB), -length(CAST(" + y +
                        " AS BLOB))) = CAST(" + y + " AS BLOB) OR (" + y + " = '' AND " + x + " IS NOT NULL))"};
            default:
                throw GenerationError(Error::unsupported_operation, "Unknown SQLite operation", code);
            }
        }

    } // namespace


    GeneratedQuery SQLiteGenerator::generate(const AnalyzedProgram& program, const QueryContext& context,
                                             const DeliveryContext& delivery) const
    {
        return Compiler(program, context).generate(delivery, nullptr);
    }


    GeneratedQuery SQLiteGenerator::generate(const AnalyzedSearch& search, const QueryContext& context,
                                             const DeliveryContext& delivery) const
    {
        return Compiler(search.program(), context).generate(delivery, &search.navigation());
    }

} // namespace logweaver::impl::query
