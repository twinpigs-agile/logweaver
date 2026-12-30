// File: tests/query/test_semantic.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/query/semantic.hpp"

#include <gtest/gtest.h>

#include <string_view>


namespace logweaver::impl::query {

    namespace {

        using enum Opcode;
        using enum ScalarType;
        using Error = SemanticErrorCode;

        AnalyzedExpression analyze_value(Expression value)
        {
            Program program;
            program.bindings.push_back({"result", std::move(value)});
            auto output = SemanticAnalyzer::analyze(program);
            return std::move(output.bindings[0].expression);
        }

        AnalyzedQuery analyze_query(Query query)
        {
            return SemanticAnalyzer::analyze({.query = std::move(query)}).query;
        }

        const auto& args(const AnalyzedExpression& value)
        {
            return std::get<AnalyzedOperation>(value.node).operands;
        }

        void reject(const Program& input, Error expected, std::optional<Opcode> opcode = {},
                    std::string_view name = {})
        {
            try {
                (void)SemanticAnalyzer::analyze(input);
                FAIL() << "Expected semantic error " << static_cast<int>(expected);
            } catch (const SemanticError& error) {
                EXPECT_EQ(error.code, expected) << error.what();
                EXPECT_NE(std::string_view(error.what()), "");
                if (opcode)
                    EXPECT_EQ(error.opcode, opcode) << error.what();
                if (!name.empty())
                    EXPECT_EQ(error.name, name) << error.what();
            }
        }

        void reject_value(Expression value, Error expected, Opcode opcode)
        {
            reject({.bindings = {{"invalid", std::move(value)}}}, expected, opcode);
        }


        TEST(WeaveQLSemantic, DefaultSchemaFieldsNowAndOriginalTree)
        {
            const Program input{.query = {
                .where = op(logical_and,
                    op(greater_equal, Field::utc_ns, op(subtract, Variable{"NOW"}, Value{300'000'000'000LL})),
                    op(greater, op(subtract, Field::received_ns, Field::utc_ns), Value{1'000'000})),
                .order_by = {{Field::counter, Direction::descending}},
                .limit = 100
            }};
            const auto result = SemanticAnalyzer::analyze(input);
            const auto& query = result.query;
            EXPECT_EQ(query.schema, event_schema());
            EXPECT_TRUE(query.select.empty());
            EXPECT_FALSE(query.from);
            EXPECT_EQ(query.limit, 100u);
            EXPECT_EQ(query.order_by.at(0).direction, Direction::descending);
            EXPECT_EQ(std::get<ResolvedField>(query.order_by[0].expression.node).index, 1u);
            const auto& filter = query.where.value();
            EXPECT_EQ(filter.type, ResultType{boolean});
            const auto& time = args(filter).at(0);
            EXPECT_EQ(std::get<ResolvedField>(args(time).at(0).node).index, 7u);
            const auto& boundary = args(time).at(1);
            EXPECT_EQ(boundary.type, ResultType{integer});
            EXPECT_EQ(std::get<Builtin>(args(boundary).at(0).node), Builtin::now);
            EXPECT_EQ(args(boundary).at(0).type, ResultType{integer});
            EXPECT_EQ(std::get<std::int64_t>(std::get<Value>(args(boundary).at(1).node)), 300'000'000'000LL);
            const auto& original = std::get<Operation>(input.query.where.value()).operands.at(0);
            EXPECT_TRUE(std::holds_alternative<FieldRef>(std::get<Operation>(original).operands.at(0)));
        }


        TEST(WeaveQLSemantic, LiteralTypesAndOutputOwnTheirData)
        {
            const auto result = analyze_value(op(tuple, Value{nullptr}, Value{true}, Value{4}, Value{2.5},
                Value{std::string("a\0b", 3)}, Value{Uuid{7, 8}}, Value{Binary{std::byte{0}, std::byte{255}}}));
            const auto& fields = std::get<TupleType>(result.type.shape).elements;
            EXPECT_EQ(fields, (std::vector<ResultType>{{null, true}, {boolean}, {integer}, {real},
                                                       {text}, {uuid}, {binary}}));
            EXPECT_EQ(std::get<std::string>(std::get<Value>(args(result)[4].node)), std::string("a\0b", 3));
            EXPECT_EQ(std::get<Binary>(std::get<Value>(args(result)[6].node)).size(), 2u);
        }


        TEST(WeaveQLSemantic, ForwardBindingsResolveToStableSlotsWithoutInlining)
        {
            Program input{.bindings = {
                {"start", op(subtract, Variable{"end"}, Variable{"window"})},
                {"window", Value{42}},
                {"end", Variable{"NOW"}}
            }, .query = {.where = op(greater, Field::utc_ns, Variable{"start"})}};
            auto result = SemanticAnalyzer::analyze(input);
            input = {};
            EXPECT_EQ(result.bindings.at(0).name, "start");
            const auto& start = result.bindings.at(0).expression;
            EXPECT_EQ(start.type, ResultType{integer});
            EXPECT_EQ(std::get<BindingRef>(args(start).at(0).node).index, 2u);
            EXPECT_EQ(std::get<BindingRef>(args(start).at(1).node).index, 1u);
            EXPECT_EQ(std::get<BindingRef>(args(*result.query.where).at(1).node).index, 0u);
            EXPECT_EQ(std::get<Builtin>(result.bindings[2].expression.node), Builtin::now);
        }


        TEST(WeaveQLSemantic, BindingErrorsIncludeUnusedBindingsAndNestedCycles)
        {
            reject({.bindings = {{"x", Value{1}}, {"x", Value{2}}}}, Error::duplicate_binding, {}, "x");
            reject({.bindings = {{"NOW", Value{1}}}}, Error::duplicate_binding, {}, "NOW");
            reject({.bindings = {{"x", Variable{"unknown"}}}}, Error::undefined_variable, {}, "unknown");
            reject({.bindings = {{"x", Variable{"x"}}}}, Error::cyclic_binding, {}, "x");
            reject({.bindings = {{"a", subquery(Query{.from = Variable{"b"}})},
                                 {"b", Variable{"c"}}, {"c", Variable{"a"}}}}, Error::cyclic_binding, {}, "a");
            reject({.bindings = {{"x", Field::tag}}}, Error::unknown_field, {}, "tag");
            EXPECT_EQ(analyze_value(Variable{"NOW"}).type, ResultType{integer});
        }


        TEST(WeaveQLSemantic, AliasesResolveAcrossBoundAndNestedQueries)
        {
            Query inner{
                .select = {{Field::hostname, {}}, {op(subtract, Field::received_ns, Field::utc_ns), "latency"}},
                .order_by = {{NamedField{"latency"}, Direction::descending}}
            };
            Program input{
                .bindings = {{"q", subquery(inner)}},
                .query = {.from = Variable{"q"}, .where = op(greater, NamedField{"latency"}, Value{1000000})}
            };
            auto output = SemanticAnalyzer::analyze(input);
            const auto& nested = *std::get<AnalyzedSubquery>(output.bindings[0].expression.node);
            EXPECT_EQ(std::get<ProjectionRef>(nested.order_by.at(0).expression.node).index, 1u);
            EXPECT_EQ(output.query.schema, nested.schema);
            EXPECT_EQ(std::get<NamedField>(nested.schema.fields.at(1).name).name, "latency");
            EXPECT_EQ(nested.schema.fields[1].type, ResultType{integer});
            EXPECT_EQ(std::get<ResolvedField>(args(*output.query.where).at(0).node).index, 1u);
            EXPECT_EQ(std::get<BindingRef>(output.query.from->node).index, 0u);

            input.query.select = {{Field::pid, {}}};
            reject(input, Error::unknown_field, {}, "pid");
            auto outer = analyze_query({.from = subquery(Query{.from = subquery(inner)}),
                                        .select = {{NamedField{"latency"}, "delay"}}});
            EXPECT_EQ(std::get<NamedField>(outer.schema.fields.at(0).name).name, "delay");
        }


        TEST(WeaveQLSemantic, ComputedProjectionSurvivesSourceMutationAndDestruction)
        {
            auto input = std::make_shared<Query>();
            input->select = {{op(subtract, Field::received_ns, Field::utc_ns), "latency"}};
            const auto output = SemanticAnalyzer::analyze({.bindings = {
                {"peak", op(max, field_of(Variable{"q"}, NamedField{"latency"}))},
                {"q", Subquery{input}}
            }});
            ASSERT_EQ(input->select.size(), 1u);
            EXPECT_EQ(input->select[0].alias, "latency");
            input->select.clear();
            input.reset();

            const auto& peak = output.bindings[0].expression;
            const auto& query = output.bindings[1].expression;
            const auto& projected = args(peak).at(0);
            EXPECT_EQ(peak.type, (ResultType{integer, true}));
            EXPECT_FALSE(std::get<AnalyzedOperation>(peak.node).group_aggregate);
            EXPECT_EQ(projected.type, collection_of({integer}));
            EXPECT_EQ(projected.source_id, query.source_id);
            const auto& field = std::get<ResolvedField>(projected.node);
            EXPECT_EQ(field.index, 0u);
            ASSERT_TRUE(field.source);
            EXPECT_EQ(std::get<BindingRef>(field.source->node).index, 1u);
            const auto& nested = *std::get<AnalyzedSubquery>(query.node);
            EXPECT_EQ(std::get<NamedField>(nested.schema.fields.at(0).name).name, "latency");
            EXPECT_EQ(std::get<AnalyzedOperation>(nested.select.at(0).node).opcode, subtract);
        }


        TEST(WeaveQLSemantic, RejectsUnknownDuplicateOrAmbiguousFields)
        {
            reject({.query = {.where = NamedField{"missing"}}}, Error::unknown_field, {}, "missing");
            reject({.query = {.select = {{Field::tag, {}}, {Field::pid, "tag"}}}},
                   Error::duplicate_output, {}, "tag");
            reject({.query = {.select = {{Field::pid, "x"}, {Field::tid, "x"}}}},
                   Error::duplicate_output, {}, "x");
            reject({.query = {.select = {{Field::pid, "tid"}}, .order_by = {{NamedField{"tid"}}}}},
                   Error::ambiguous_field, {}, "tid");
            reject({.query = {.select = {{Field::pid, "p"}}, .where = op(equal, NamedField{"p"}, Value{1})}},
                   Error::unknown_field, {}, "p");
            reject({.bindings = {{"x", field_of(subquery(Query{}), NamedField{"missing"})}}},
                   Error::unknown_field, {}, "missing");
            reject({.bindings = {{"x", field_of(Value{1}, Field::pid)}}}, Error::type_mismatch, {}, "pid");
        }


        TEST(WeaveQLSemantic, ArithmeticPredicatesAndFunctionsAreTypedWithoutFolding)
        {
            const auto product = analyze_value(op(multiply, op(add, Value{1}, Value{2.5}), Value{3}));
            EXPECT_EQ(product.type, ResultType{real});
            EXPECT_EQ(args(product)[0].type, ResultType{real});
            EXPECT_EQ(args(args(product)[0])[0].type, ResultType{integer});
            EXPECT_EQ(analyze_value(op(divide, Value{1}, Value{0})).type, ResultType{real});
            EXPECT_EQ(analyze_value(op(modulo, Value{7}, Value{2})).type, ResultType{integer});
            EXPECT_EQ(analyze_value(op(negate, Value{3})).type, ResultType{integer});
            EXPECT_EQ(analyze_value(op(power, Value{2}, Value{3})).type, ResultType{real});
            for (const auto code : {Opcode::abs, Opcode::floor, Opcode::ceil, Opcode::round, Opcode::sqrt})
                EXPECT_EQ(analyze_value(op(code, Value{3.5})).type, ResultType{real});
            for (const auto code : {lower, upper, trim})
                EXPECT_EQ(analyze_value(op(code, Value{"text"})).type, ResultType{text});
            for (const auto code : {contains, starts_with, ends_with, like})
                EXPECT_EQ(analyze_value(op(code, Value{"text"}, Value{"t"})).type, ResultType{boolean});
            EXPECT_EQ(analyze_value(op(length, Value{Binary{}})).type, ResultType{integer});
            EXPECT_EQ(analyze_value(op(substring, Value{"abc"}, Value{1}, Value{2})).type, ResultType{text});
            EXPECT_EQ(analyze_value(op(concat, Value{"a"}, Value{"b"}, Value{"c"})).type, ResultType{text});
            for (const auto code : {equal, not_equal, less, less_equal, greater, greater_equal})
                EXPECT_EQ(analyze_value(op(code, Value{2.5}, Value{3})).type, ResultType{boolean});
        }


        TEST(WeaveQLSemantic, InvalidArityTypesAndDiagnostics)
        {
            reject_value(op(add, Value{1}), Error::invalid_arity, add);
            reject_value(op(count, Value{1}, Value{2}), Error::invalid_arity, count);
            reject_value(op(exists), Error::invalid_arity, exists);
            reject_value(op(logical_or, Value{false}), Error::invalid_arity, logical_or);
            reject_value(op(substring, Value{"a"}), Error::invalid_arity, substring);
            reject_value(op(modulo, Value{2.0}, Value{3}), Error::type_mismatch, modulo);
            reject_value(op(logical_not, Value{1}), Error::type_mismatch, logical_not);
            reject_value(op(length, Value{true}), Error::type_mismatch, length);
            reject_value(op(Opcode::round, Value{1.2}, Value{2.5}), Error::type_mismatch, Opcode::round);
            reject_value(op(equal, Value{Uuid{}}, Value{"uuid"}), Error::type_mismatch, equal);
            try {
                (void)analyze_value(op(add, Value{1}, Value{"2"}));
                FAIL();
            } catch (const SemanticError& error) {
                EXPECT_EQ(error.binding, "result");
                EXPECT_EQ(error.opcode, add);
                EXPECT_EQ(error.code, Error::type_mismatch);
                EXPECT_NE(std::string_view(error.what()).find("number"), std::string_view::npos);
                EXPECT_NE(std::string_view(error.what()).find("text"), std::string_view::npos);
            }
        }


        TEST(WeaveQLSemantic, NullableListsTuplesAndComparisons)
        {
            const auto numbers = analyze_value(op(list, Value{1}, Value{nullptr}, Value{2.5}));
            EXPECT_EQ(numbers.type, list_of({real, true}));
            const auto pairs = analyze_value(op(list, op(tuple, Value{1}, Value{"a"}),
                                                     op(tuple, Value{3.5}, Value{nullptr})));
            EXPECT_EQ(pairs.type, list_of({TupleType{{{real}, {text, true}}}}));
            EXPECT_EQ(analyze_value(op(list, op(list), op(list, Value{1}))).type, list_of(list_of({integer})));
            EXPECT_EQ(analyze_value(op(add, Value{nullptr}, Value{1})).type, (ResultType{integer, true}));
            EXPECT_EQ(analyze_value(op(logical_or, Value{true}, Value{nullptr})).type, (ResultType{boolean, true}));
            EXPECT_EQ(analyze_value(op(is_null, Value{nullptr})).type, ResultType{boolean});
            EXPECT_EQ(analyze_value(op(is_not_null, Value{nullptr})).type, ResultType{boolean});
            EXPECT_EQ(analyze_value(op(equal, op(tuple, Value{nullptr}), op(tuple, Value{2}))).type,
                      (ResultType{boolean, true}));
            reject_value(op(list, Value{1}, Value{"x"}), Error::type_mismatch, list);
            reject_value(op(list, op(list, Value{true}), op(list, Value{1})), Error::type_mismatch, list);
            reject_value(op(less, op(tuple, Value{1}), op(tuple, Value{1}, Value{2})), Error::type_mismatch, less);
        }


        TEST(WeaveQLSemantic, MembershipConsumesListsAndProjectedSubqueries)
        {
            const auto key = op(tuple, Value{"server"}, Value{1});
            const auto rows = subquery(Query{.select = {{Field::hostname, {}}, {Field::pid, {}}}});
            const auto ids = subquery(Query{.select = {{Field::pid, {}}}});
            for (const auto code : {in, not_in}) {
                EXPECT_EQ(analyze_value(op(code, key, rows)).type, ResultType{boolean});
                EXPECT_EQ(analyze_value(op(code, Value{2}, ids)).type, ResultType{boolean});
                EXPECT_EQ(analyze_value(op(code, key, op(list, key))).type, ResultType{boolean});
                EXPECT_EQ(analyze_value(op(code, Value{2}, op(list))).type, ResultType{boolean});
                EXPECT_EQ(analyze_value(op(code, Value{2}, op(list, Value{nullptr}, Value{3.5}))).type,
                          (ResultType{boolean, true}));
                reject_value(op(code, key, ids), Error::type_mismatch, code);
                reject_value(op(code, Value{1}, rows), Error::type_mismatch, code);
                reject_value(op(code, key, op(list, op(tuple, Value{1}, Value{"x"}))), Error::type_mismatch, code);
                reject_value(op(code, Value{2}, Value{2}), Error::type_mismatch, code);
            }
            EXPECT_EQ(analyze_value(op(exists, rows)).type, ResultType{boolean});
            EXPECT_EQ(analyze_value(op(exists, op(list))).type, ResultType{boolean});
            reject_value(op(exists, Value{nullptr}), Error::type_mismatch, exists);
        }


        TEST(WeaveQLSemantic, ProjectedCollectionsKeepTheirSourceAcrossBindings)
        {
            const auto source = subquery(Query{});
            Program input{.bindings = {
                {"latency", op(subtract, Variable{"arrival"}, field_of(Variable{"copy"}, Field::utc_ns))},
                {"arrival", field_of(source, Field::received_ns)},
                {"copy", Variable{"events"}}, {"events", source},
                {"large", op(greater, Variable{"latency"}, Value{1000})},
                {"worst", op(max, Variable{"latency"})}
            }};
            const auto analyzed = SemanticAnalyzer::analyze(input);
            const auto& output = analyzed.bindings;
            const auto identity = output[3].expression.source_id;
            ASSERT_TRUE(identity);
            for (const auto index : {0, 1, 2, 4})
                EXPECT_EQ(output[index].expression.source_id, identity);
            EXPECT_EQ(output[0].expression.type, collection_of({integer}));
            EXPECT_EQ(output[4].expression.type, collection_of({boolean}));
            EXPECT_EQ(output[5].expression.type, (ResultType{integer, true}));
            EXPECT_FALSE(output[5].expression.source_id);
            input.bindings[3].expression = subquery(Query{});
            reject(input, Error::unrelated_collections, subtract);
        }


        TEST(WeaveQLSemantic, ExplicitSequencesReduceToNullableValuesExceptCount)
        {
            const auto events = subquery(Query{.limit = 0});
            const auto ids = field_of(events, Field::pid);
            EXPECT_EQ(analyze_value(events).type, collection_of({event_schema()}));
            EXPECT_EQ(analyze_value(op(count, events)).type, ResultType{integer});
            for (const auto code : {first, last, single}) {
                const auto row = op(code, events);
                EXPECT_EQ(analyze_value(row).type, (ResultType{event_schema(), true}));
                EXPECT_EQ(analyze_value(field_of(row, Field::blob)).type, (ResultType{binary, true}));
                EXPECT_EQ(analyze_value(op(code, ids)).type, (ResultType{integer, true}));
                reject_value(op(code, Value{1}), Error::type_mismatch, code);
            }
            for (const auto code : {sum, min, max})
                EXPECT_EQ(analyze_value(op(code, ids)).type, (ResultType{integer, true}));
            EXPECT_EQ(analyze_value(op(avg, ids)).type, (ResultType{real, true}));
            EXPECT_EQ(analyze_value(op(count, op(list))).type, ResultType{integer});
            EXPECT_EQ(analyze_value(op(first, op(list))).type, (ResultType{null, true}));
            reject_value(op(sum, events), Error::type_mismatch, sum);
            reject_value(op(avg, field_of(events, Field::tag)), Error::type_mismatch, avg);
            reject_value(op(count), Error::invalid_aggregate, count);
        }


        TEST(WeaveQLSemantic, QueryContextsNeverImplicitlyScalarizeACollection)
        {
            const auto events = subquery(Query{});
            const auto ids = field_of(events, Field::pid);
            reject({.query = {.from = Value{1}}}, Error::invalid_source);
            reject({.query = {.from = op(first, events)}}, Error::invalid_source);
            reject({.query = {.from = ids}}, Error::invalid_source);
            reject({.query = {.where = Field::pid}}, Error::invalid_predicate);
            reject({.query = {.where = op(greater, ids, Value{0})}}, Error::invalid_predicate);
            reject({.query = {.select = {{ids, "ids"}}}}, Error::type_mismatch);
            reject({.query = {.group_by = {Field::pid}, .having = Value{42}}}, Error::invalid_predicate);
            reject({.query = {.group_by = {ids}}}, Error::invalid_grouping);
            reject({.query = {.order_by = {{ids}}}}, Error::invalid_ordering);
            reject({.query = {.order_by = {{op(list, Field::tag)}}}}, Error::invalid_ordering);
            EXPECT_EQ(analyze_query({.where = op(exists, events)}).where->type, ResultType{boolean});
        }


        TEST(WeaveQLSemantic, GroupKeysMatchResolvedExpressionsAndPermitDerivedValues)
        {
            const auto key = op(lower, Field::hostname);
            const auto group = analyze_query({
                .select = {{key, "host"}, {op(add, Field::severity, Value{1}), "level"},
                           {op(count), "n"}, {op(avg, Field::pid), "mean"}},
                .group_by = {op(lower, NamedField{"hostname"}), Field::severity},
                .having = op(greater, op(count), Value{2}),
                .order_by = {{NamedField{"n"}, Direction::descending}, {key}}
            });
            EXPECT_EQ(group.schema.fields[2].type, ResultType{integer});
            EXPECT_EQ(group.schema.fields[3].type, (ResultType{real, true}));
            EXPECT_TRUE(std::get<AnalyzedOperation>(group.select[2].node).group_aggregate);
            EXPECT_EQ(group.having->type, ResultType{boolean});
            EXPECT_EQ(std::get<ProjectionRef>(group.order_by[0].expression.node).index, 2u);
            const auto nested = subquery(Query{.select = {{op(sum, Field::pid), "total"}}});
            const auto outer = analyze_query({.from = nested, .select = {{op(max, NamedField{"total"}), "peak"}}});
            EXPECT_EQ(outer.schema.fields[0].type, (ResultType{integer, true}));
        }


        TEST(WeaveQLSemantic, RejectsIllegalGroupingAndAggregateContexts)
        {
            reject({.query = {.where = op(greater, op(count), Value{0})}}, Error::invalid_aggregate, count);
            reject({.query = {.group_by = {op(avg, Field::pid)}}}, Error::invalid_aggregate, avg);
            reject({.query = {.select = {{op(sum, op(add, op(avg, Field::pid), Value{1})), "s"}}}},
                   Error::invalid_aggregate, sum);
            reject({.query = {.select = {{Field::tag, {}}, {op(count), "n"}}}}, Error::invalid_grouping, {}, "tag");
            reject({.query = {.select = {{Field::tag, {}}}, .group_by = {op(lower, Field::tag)}}},
                   Error::invalid_grouping, {}, "tag");
            reject({.query = {.select = {{op(count), "n"}}, .order_by = {{Field::tag}}}}, Error::invalid_grouping);
            reject({.query = {.select = {{op(count), "n"}}, .having = op(equal, Field::pid, Value{3})}},
                   Error::invalid_grouping);
            reject({.query = {.having = Value{true}}}, Error::invalid_grouping);
            reject({.query = {.group_by = {Field::pid}}}, Error::invalid_grouping);
        }


        TEST(WeaveQLSemantic, RejectsMissingAndCyclicRecursiveNodes)
        {
            reject({.query = {.from = Subquery{}}}, Error::invalid_node);
            reject({.query = {.where = FieldAccess{nullptr, Field::tag}}}, Error::invalid_node);
            reject({.query = {.where = FieldRef{static_cast<Field>(999)}}}, Error::invalid_node);
            reject({.query = {.where = op(static_cast<Opcode>(-1))}}, Error::invalid_node);

            auto query = std::make_shared<Query>();
            query->from = Subquery{query};
            reject({.query = {.from = Subquery{query}}}, Error::invalid_node);
            query->from.reset();
            auto recursive = std::make_shared<Expression>();
            *recursive = FieldAccess{recursive, Field::tag};
            reject({.query = {.where = *recursive}}, Error::invalid_node);
            *recursive = Value{};
        }

    } // namespace

} // namespace logweaver::impl::query
