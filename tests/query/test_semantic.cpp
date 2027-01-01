// File: tests/query/test_semantic.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/query/semantic.hpp"
#include "../../src/query/calendar.hpp"

#include <gtest/gtest.h>

#include <array>
#include <limits>
#include <string_view>


namespace logweaver::impl::query {

    namespace {

        using enum Opcode;
        using enum ScalarType;
        using Error = SemanticErrorCode;

        Expression since(Expression start = Value{Timestamp{0}})
        {
            return op(greater_equal, Field::time, std::move(start));
        }

        AnalyzedProgram analyze_main(Expression predicate)
        {
            return SemanticAnalyzer::analyze({.query = {std::move(predicate)}});
        }

        AnalyzedExpression analyze_value(Expression value)
        {
            Program program{.query = {since()}};
            program.bindings.push_back({"result", std::move(value)});
            auto output = SemanticAnalyzer::analyze(program);
            return std::move(output.bindings[0].expression);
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
            const Program input{.query = {op(logical_and,
                since(op(subtract, Variable{"NOW"}, Value{Duration{300'000'000'000LL}})),
                op(greater, op(subtract, Field::received_ns, Field::time), Value{Duration{1'000'000}}))}};
            const auto result = SemanticAnalyzer::analyze(input);
            EXPECT_EQ(result.query.schema(), event_schema());
            const auto& filter = *result.query.predicate;
            EXPECT_EQ(filter.type, (ResultType{boolean, true}));
            const auto& time = args(filter).at(0);
            EXPECT_EQ(std::get<ResolvedField>(args(time).at(0).node).index, 7u);
            const auto& boundary = args(time).at(1);
            EXPECT_EQ(boundary.type, (ResultType{timestamp, true}));
            EXPECT_EQ(std::get<Builtin>(args(boundary).at(0).node), Builtin::now);
            EXPECT_EQ(args(boundary).at(0).type, ResultType{timestamp});
            EXPECT_EQ(std::get<Duration>(std::get<Value>(args(boundary).at(1).node)).ns, 300'000'000'000LL);
            EXPECT_EQ(result.time_scope.lower.at(0).value.get(), &boundary);
            const auto& original = std::get<Operation>(input.query.predicate).operands.at(0);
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
                {"window", Value{Duration{42}}},
                {"end", Variable{"NOW"}}
            }, .query = {.predicate = op(greater, Field::time, Variable{"start"})}};
            auto result = SemanticAnalyzer::analyze(input);
            input = {};
            EXPECT_EQ(result.bindings.at(0).name, "start");
            const auto& start = result.bindings.at(0).expression;
            EXPECT_EQ(start.type, (ResultType{timestamp, true}));
            EXPECT_EQ(std::get<BindingRef>(args(start).at(0).node).index, 2u);
            EXPECT_EQ(std::get<BindingRef>(args(start).at(1).node).index, 1u);
            EXPECT_EQ(std::get<BindingRef>(args(*result.query.predicate).at(1).node).index, 0u);
            EXPECT_EQ(std::get<Builtin>(result.bindings[2].expression.node), Builtin::now);
        }


        TEST(WeaveQLSemantic, BindingErrorsIncludeUnusedBindingsAndNestedCycles)
        {
            reject({.bindings = {{"x", Value{1}}, {"x", Value{2}}}}, Error::duplicate_binding, {}, "x");
            reject({.bindings = {{"NOW", Value{1}}}}, Error::reserved_binding, {}, "NOW");
            reject({.bindings = {{"x", Variable{"unknown"}}}}, Error::undefined_variable, {}, "unknown");
            reject({.bindings = {{"x", Variable{"x"}}}}, Error::cyclic_binding, {}, "x");
            reject({.bindings = {{"a", subquery(Query{.predicate = Variable{"b"}})},
                                 {"b", Variable{"c"}}, {"c", Variable{"a"}}}}, Error::cyclic_binding, {}, "a");
            reject({.bindings = {{"x", Field::tag}}}, Error::unknown_field, {}, "tag");
            EXPECT_EQ(analyze_value(Variable{"NOW"}).type, ResultType{timestamp});
        }


        TEST(WeaveQLSemantic, CompleteNestedEventsSurviveMutationAndDestruction)
        {
            auto input = std::make_shared<Query>();
            input->predicate = op(greater_equal, Field::severity, NamedConstant{"error"});
            input->order_by = {{NamedField{"time"}, Direction::descending}, {Field::tag}};
            input->limit = 10;
            const auto output = SemanticAnalyzer::analyze({.bindings = {
                {"latest", field_of(op(first, Variable{"q"}), Field::time)},
                {"q", Subquery{input}}
            }, .query = {since()}});
            input->predicate.reset();
            input->order_by.clear();
            input.reset();
            EXPECT_EQ(output.bindings[0].expression.type, (ResultType{timestamp, true}));
            const auto& nested = *std::get<AnalyzedSubquery>(output.bindings[1].expression.node);
            EXPECT_EQ(nested.schema(), event_schema());
            EXPECT_EQ(nested.predicate->type, ResultType{boolean});
            EXPECT_EQ(nested.order_by.at(0).direction, Direction::descending);
            EXPECT_EQ(nested.order_by.at(0).expression.type, ResultType{timestamp});
            EXPECT_EQ(nested.order_by.at(1).direction, Direction::ascending);
            EXPECT_EQ(nested.limit, 10u);
        }


        TEST(WeaveQLSemantic, OnlyLogicalEventFieldsAreVisible)
        {
            for (const auto* name : {"missing", "ingestion_id", "utc_ns"}) {
                reject({.query = {NamedField{name}}}, Error::unknown_field, {}, name);
                reject({.bindings = {{"x", field_of(subquery({}), NamedField{name})}}}, Error::unknown_field, {}, name);
            }
            reject({.bindings = {{"x", field_of(Value{1}, Field::pid)}}}, Error::type_mismatch, {}, "pid");
            EXPECT_EQ(analyze_main(since(op(add, Value{Timestamp{0}}, Value{Duration{1}}))).time_scope.lower.size(), 1u);
            const auto events = subquery({});
            EXPECT_EQ(analyze_value(field_of(events, Field::time_base)).type, collection_of({timestamp}));
            EXPECT_EQ(analyze_value(field_of(events, Field::monotonic_ns)).type, collection_of({duration}));
        }


        TEST(WeaveQLSemantic, ArithmeticPredicatesAndFunctionsAreTypedWithoutFolding)
        {
            const auto product = analyze_value(op(multiply, op(add, Value{1}, Value{2.5}), Value{3}));
            EXPECT_EQ(product.type, (ResultType{real, true}));
            EXPECT_EQ(args(product)[0].type, (ResultType{real, true}));
            EXPECT_EQ(args(args(product)[0])[0].type, ResultType{integer});
            EXPECT_EQ(analyze_value(op(divide, Value{1}, Value{0})).type, (ResultType{real, true}));
            EXPECT_EQ(analyze_value(op(modulo, Value{7}, Value{2})).type, (ResultType{integer, true}));
            EXPECT_EQ(analyze_value(op(negate, Value{3})).type, (ResultType{integer, true}));
            EXPECT_EQ(analyze_value(op(power, Value{2}, Value{3})).type, (ResultType{real, true}));
            for (const auto code : {Opcode::abs, Opcode::floor, Opcode::ceil, Opcode::round, Opcode::sqrt})
                EXPECT_EQ(analyze_value(op(code, Value{3.5})).type, (ResultType{real, code == Opcode::sqrt}));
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


        TEST(WeaveQLSemantic, MembershipConsumesListsAndAlignedFieldTuples)
        {
            const auto key = op(tuple, Value{"server"}, Value{1});
            const auto events = subquery({});
            const auto ids = field_of(events, Field::pid);
            const auto rows = op(tuple, field_of(events, Field::hostname), ids);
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
                {"latency", op(subtract, Variable{"arrival"}, field_of(Variable{"copy"}, Field::time))},
                {"arrival", field_of(source, Field::received_ns)},
                {"copy", Variable{"events"}}, {"events", source},
                {"large", op(greater, Variable{"latency"}, Value{Duration{1000}})},
                {"worst", op(max, Variable{"latency"})}
            }, .query = {since()}};
            const auto analyzed = SemanticAnalyzer::analyze(input);
            const auto& output = analyzed.bindings;
            const auto identity = output[3].expression.source_id;
            ASSERT_TRUE(identity);
            for (const auto index : {0, 1, 2, 4})
                EXPECT_EQ(output[index].expression.source_id, identity);
            EXPECT_EQ(output[0].expression.type, collection_of({duration, true}));
            EXPECT_EQ(output[4].expression.type, collection_of({boolean, true}));
            EXPECT_EQ(output[5].expression.type, (ResultType{duration, true}));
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
                reject_value(op(code, Value{1}), Error::invalid_aggregate, code);
            }
            for (const auto code : {sum, min, max})
                EXPECT_EQ(analyze_value(op(code, ids)).type, (ResultType{integer, true}));
            EXPECT_EQ(analyze_value(op(avg, ids)).type, (ResultType{real, true}));
            EXPECT_EQ(analyze_value(op(count, op(list))).type, ResultType{integer});
            EXPECT_EQ(analyze_value(op(first, op(list))).type, (ResultType{null, true}));
            reject_value(op(sum, events), Error::invalid_aggregate, sum);
            reject_value(op(avg, field_of(events, Field::tag)), Error::invalid_aggregate, avg);
            reject_value(op(count), Error::invalid_arity, count);
        }


        TEST(WeaveQLSemantic, PredicatesAndSortKeysNeverScalarizeCollections)
        {
            const auto ids = field_of(subquery({}), Field::pid);
            reject({.query = {Field::pid}}, Error::invalid_main_predicate);
            reject({.query = {op(greater, ids, Value{0})}}, Error::invalid_main_predicate);
            reject({.bindings = {{"q", subquery({.predicate = Field::pid})}}}, Error::invalid_subquery_predicate);
            for (const auto& invalid : {ids, op(list, Field::tag), op(first, subquery({}))})
                reject({.bindings = {{"q", subquery({.order_by = {{invalid}}})}}}, Error::invalid_ordering);
            reject({.bindings = {{"q", subquery({.order_by = {{Field::tag, static_cast<Direction>(9)}}})}}},
                   Error::invalid_ordering);
            for (const auto code : {count, sum, avg, min, max, first, last, single})
                reject_value(op(code, Value{1}), Error::invalid_aggregate, code);
        }


        TEST(WeaveQLSemantic, TemporalArithmeticKeepsUnitsAndRejectsImplicitConversions)
        {
            const Value t = Timestamp{-3};
            const Value d = Duration{4};
            EXPECT_EQ(analyze_value(t).type, ResultType{timestamp});
            EXPECT_EQ(analyze_value(d).type, ResultType{duration});
            for (const auto& expr : {op(add, t, d), op(add, d, t), op(subtract, t, d)})
                EXPECT_EQ(analyze_value(expr).type, (ResultType{timestamp, true}));
            for (const auto& expr : {op(subtract, t, t), op(subtract, d, d), op(add, d, d), op(negate, d),
                                     op(multiply, d, Value{3}), op(multiply, Value{3}, d)})
                EXPECT_EQ(analyze_value(expr).type, (ResultType{duration, true}));
            EXPECT_EQ(analyze_value(op(divide, d, d)).type, (ResultType{real, true}));
            EXPECT_EQ(analyze_value(op(subtract, op(min, op(list, t)), t)).type, (ResultType{duration, true}));
            for (const auto& expr : {op(add, t, t), op(add, d, Value{1}), op(subtract, t, Value{1}),
                                     op(subtract, d, t), op(negate, t), op(multiply, d, Value{2.5}),
                                     op(divide, d, Value{1}), op(multiply, t, d), op(equal, t, d),
                                     op(less, t, Value{0}), op(greater, d, Value{0})})
                reject_value(expr, Error::type_mismatch, std::get<Operation>(expr).opcode);
        }


        TEST(WeaveQLSemantic, NamedLevelsUsePublicCodesAndOrderedSeverityCollections)
        {
            constexpr std::array names{"trace", "debug", "info", "warning", "error", "critical", "fatal", "system"};
            for (std::size_t i = 0; i < names.size(); ++i) {
                const auto level = analyze_value(NamedConstant{names[i]});
                EXPECT_EQ(level.type, ResultType{severity});
                EXPECT_EQ(std::get<Severity>(std::get<Value>(level.node)), static_cast<Severity>(i));
            }
            const auto levels = field_of(subquery({.order_by = {{Field::severity}}}), Field::severity);
            for (const auto code : {min, max}) {
                const auto reduced = analyze_value(op(code, levels));
                EXPECT_EQ(reduced.type, (ResultType{severity, true}));
                EXPECT_EQ(std::get<AnalyzedOperation>(reduced.node).opcode, code);
            }
            const auto threshold = NamedConstant{"error"};
            const auto filter = op(logical_and, since(), op(greater_equal, Field::severity, threshold),
                                   op(in, Field::severity, op(list, threshold, NamedConstant{"fatal"})));
            EXPECT_EQ(analyze_main(filter).query.predicate->type, ResultType{boolean});
            reject_value(op(sum, levels), Error::invalid_aggregate, sum);
            reject_value(op(less, threshold, Value{4}), Error::type_mismatch, less);
            reject_value(op(add, threshold, Value{1}), Error::type_mismatch, add);
            reject({.query = {Value{Severity{8}}}}, Error::invalid_node);
            reject({.query = {NamedConstant{"unknown"}}}, Error::unknown_constant, {}, "unknown");
            reject({.query = {Variable{"FOREVER"}}}, Error::undefined_variable, {}, "FOREVER");
        }


        TEST(WeaveQLSemantic, AllEightTimeChainsNormalizeDirectionAndKeepEndpointStrictness)
        {
            const Value start = Timestamp{-5};
            const Value end = Timestamp{8};
            for (const bool ascending : {true, false}) {
                const auto strict = ascending ? less : greater;
                const auto inclusive = ascending ? less_equal : greater_equal;
                for (const auto a : {strict, inclusive}) {
                    for (const auto b : {strict, inclusive}) {
                        const ComparisonChain input{{ascending ? start : end, NamedField{"time"},
                                                     ascending ? end : start}, {a, b}};
                        const auto output = analyze_main(input);
                        const auto& chain = std::get<AnalyzedComparisonChain>(output.query.predicate->node);
                        EXPECT_EQ(chain.operators, input.operators);
                        ASSERT_EQ(chain.operands.size(), 3u);
                        const auto& scope = output.time_scope;
                        ASSERT_EQ(scope.lower.size(), 1u);
                        ASSERT_EQ(scope.upper.size(), 1u);
                        EXPECT_EQ(scope.lower[0].inclusive, (ascending ? a : b) == inclusive);
                        EXPECT_EQ(scope.upper[0].inclusive, (ascending ? b : a) == inclusive);
                        EXPECT_EQ(std::get<Value>(scope.lower[0].value->node), start);
                        EXPECT_EQ(std::get<Value>(scope.upper[0].value->node), end);
                        EXPECT_EQ(scope.lower[0].value.get(), &chain.operands[ascending ? 0 : 2]);
                    }
                }
            }
        }


        TEST(WeaveQLSemantic, LongChainsCheckAdjacentTypesNullabilityAndWholeChainAlignment)
        {
            const auto middle = op(first, op(list, Value{2}));
            const auto valid = analyze_value(ComparisonChain{{Value{1}, middle, Value{2.5}, Value{3}},
                                                             {less, less_equal, less}});
            EXPECT_EQ(valid.type, (ResultType{boolean, true}));
            EXPECT_EQ(std::get<AnalyzedComparisonChain>(valid.node).operands.size(), 4u);
            const auto events = subquery({});
            const auto ids = field_of(events, Field::pid);
            ComparisonChain chain{{ids, Value{4}, field_of(events, Field::tid)}, {greater_equal, greater}};
            EXPECT_EQ(analyze_value(chain).type, collection_of({boolean}));
            chain.operands.back() = field_of(subquery({}), Field::tid);
            reject_value(chain, Error::unrelated_collections, greater);
            chain.operands.back() = Value{Duration{1}};
            reject_value(chain, Error::type_mismatch, greater);
        }


        TEST(WeaveQLSemantic, ChainsRejectMissingOperandsOperatorsAndChangesOfDirection)
        {
            for (const auto& chain : {ComparisonChain{}, ComparisonChain{{Value{1}}, {}},
                                      ComparisonChain{{Value{1}, Value{2}}, {less, less}},
                                      ComparisonChain{{Value{1}, Value{2}, Value{3}}, {less}}})
                reject({.query = {chain}}, Error::invalid_chain);
            for (const auto code : {equal, not_equal, add})
                reject_value(ComparisonChain{{Value{1}, Value{2}, Value{3}}, {less, code}}, Error::invalid_chain, code);
            for (const auto code : {greater, greater_equal})
                reject_value(ComparisonChain{{Value{1}, Value{2}, Value{3}}, {less, code}}, Error::mixed_directions, code);
        }


        TEST(WeaveQLSemantic, MandatoryConjunctsKeepEveryBoundWithoutAdjustingSignedExtremes)
        {
            const Value low = Timestamp{std::numeric_limits<std::int64_t>::min()};
            const Value high = Timestamp{std::numeric_limits<std::int64_t>::max()};
            const auto scope = analyze_main(op(logical_and, op(greater, low, Field::time),
                op(logical_and, op(less, high, Field::time), op(less_equal, Field::time, Variable{"NOW"})),
                since(low), op(logical_or, since(), Value{true}), op(logical_not, since()))).time_scope;
            ASSERT_EQ(scope.lower.size(), 2u);
            ASSERT_EQ(scope.upper.size(), 2u);
            EXPECT_FALSE(scope.lower[0].inclusive);
            EXPECT_FALSE(scope.upper[0].inclusive);
            EXPECT_TRUE(scope.lower[1].inclusive);
            EXPECT_TRUE(scope.upper[1].inclusive);
            EXPECT_EQ(std::get<Value>(scope.lower[0].value->node), high);
            EXPECT_EQ(std::get<Value>(scope.upper[0].value->node), low);
            EXPECT_EQ(std::get<Builtin>(scope.upper[1].value->node), Builtin::now);
            const auto point = analyze_main(op(equal, Variable{"NOW"}, Field::time)).time_scope;
            EXPECT_EQ(point.lower.at(0).value, point.upper.at(0).value);
            EXPECT_TRUE(point.lower.at(0).inclusive && point.upper.at(0).inclusive);
        }


        TEST(WeaveQLSemantic, AbsentUpperIsDistinctFromNullableTimestamp)
        {
            EXPECT_TRUE(analyze_main(since()).time_scope.upper.empty());
            const auto nullable = op(first, op(list, Value{Timestamp{1}}, Value{nullptr}));
            const auto result = analyze_main(op(logical_and, since(nullable), op(less, Field::time, nullable)));
            EXPECT_EQ(result.time_scope.lower.at(0).value->type, (ResultType{timestamp, true}));
            EXPECT_EQ(result.time_scope.upper.at(0).value->type, (ResultType{timestamp, true}));
            EXPECT_EQ(result.query.predicate->type, (ResultType{boolean, true}));
        }


        TEST(WeaveQLSemantic, OnlyMandatoryIndependentMainTimeComparisonsProvideScope)
        {
            const auto local = subquery({.predicate = since()});
            for (const auto& predicate : {Expression{Value{true}}, op(less, Field::time, Variable{"NOW"}),
                    op(logical_or, since(), since()), op(logical_not, since()), op(exists, local),
                    op(greater, Field::received_ns, Variable{"NOW"}), since(Field::received_ns),
                    since(op(max, field_of(local, Field::time))), since(field_of(op(first, local), Field::time)),
                    op(not_equal, Field::time, Variable{"NOW"})})
                reject({.query = {predicate}}, Error::missing_time_lower_bound, {}, "time");
        }


        TEST(WeaveQLSemantic, MixedChainKeepsEventDependentEdgeAndClassifiesForwardAliases)
        {
            Program input{.bindings = {
                {"end", op(add, Variable{"latest"}, Value{Duration{1}})},
                {"latest", op(max, field_of(Variable{"q"}, Field::time))},
                {"q", subquery({})},
                {"start", op(subtract, Variable{"sample"}, Value{Duration{10}})},
                {"sample", Variable{"NOW"}}
            }, .query = {ComparisonChain{{Variable{"start"}, Field::time, Variable{"end"}}, {less_equal, less}}}};
            const auto result = SemanticAnalyzer::analyze(input);
            for (std::size_t i = 0; i < 5; ++i)
                EXPECT_EQ(result.bindings[i].depends_on_events, i < 3);
            EXPECT_EQ(std::get<BindingRef>(result.time_scope.lower.at(0).value->node).index, 3u);
            EXPECT_TRUE(result.time_scope.upper.empty());
            const auto& chain = std::get<AnalyzedComparisonChain>(result.query.predicate->node);
            EXPECT_EQ(std::get<BindingRef>(chain.operands.at(2).node).index, 0u);
            EXPECT_EQ(chain.operators.at(1), less);
            input.query.predicate = since(Variable{"end"});
            reject(input, Error::missing_time_lower_bound);
        }


        TEST(WeaveQLSemantic, NestedQueriesShareMainScopeAndRetainLocalFilters)
        {
            const auto errors = subquery({.predicate = op(greater_equal, Field::severity, NamedConstant{"error"})});
            const auto local = op(logical_and, since(Value{Timestamp{5}}),
                                  op(in, Field::pid, field_of(errors, Field::pid)));
            const auto recent = subquery({.predicate = local,
                .order_by = {{Field::time, Direction::descending}, {Field::pid}}, .limit = 20});
            const auto result = SemanticAnalyzer::analyze({.bindings = {
                {"start", op(subtract, Variable{"NOW"}, Value{Duration{60'000'000'000LL}})},
                {"events", recent}, {"pids", field_of(Variable{"events"}, Field::pid)}
            }, .query = {op(logical_and, since(Variable{"start"}), op(in, Field::pid, Variable{"pids"}))}});
            ASSERT_EQ(result.time_scope.lower.size(), 1u);
            EXPECT_EQ(std::get<BindingRef>(result.time_scope.lower[0].value->node).index, 0u);
            const auto& outer = *std::get<AnalyzedSubquery>(result.bindings.at(1).expression.node);
            EXPECT_EQ(outer.limit, 20u);
            EXPECT_EQ(outer.order_by.size(), 2u);
            const auto& conditions = args(outer.predicate.value());
            EXPECT_EQ(std::get<Value>(args(conditions.at(0)).at(1).node), Value{Timestamp{5}});
            const auto& source = std::get<ResolvedField>(args(conditions.at(1)).at(1).node).source;
            const auto& inner = *std::get<AnalyzedSubquery>(source->node);
            EXPECT_EQ(inner.schema(), result.query.schema());
            EXPECT_EQ(std::get<Value>(args(inner.predicate.value()).at(1).node), Value{Severity::error});
        }


        TEST(WeaveQLSemantic, RejectsMissingAndCyclicRecursiveNodes)
        {
            reject({.query = {.predicate = Subquery{}}}, Error::invalid_node);
            reject({.query = {.predicate = FieldAccess{nullptr, Field::tag}}}, Error::invalid_node);
            reject({.query = {.predicate = FieldRef{static_cast<Field>(999)}}}, Error::invalid_node);
            reject({.query = {.predicate = op(static_cast<Opcode>(-1))}}, Error::invalid_node);

            auto query = std::make_shared<Query>();
            query->predicate = Subquery{query};
            reject({.query = {.predicate = Subquery{query}}}, Error::invalid_node);
            query->predicate.reset();
            auto recursive = std::make_shared<Expression>();
            *recursive = FieldAccess{recursive, Field::tag};
            reject({.query = {.predicate = *recursive}}, Error::invalid_node);
            *recursive = Value{};
        }

        TEST(WeaveQLSemantic, W32_A_LiteralsAndTypes)
        {
            for (const Date d : {Date{2026, 12, 1}, Date{2024, 2, 29}})
                EXPECT_EQ(analyze_value(Value{d}).type, ResultType{date});
            for (const Date d : {Date{2025, 2, 29}, Date{2026, 4, 31}, Date{2026, 13, 1},
                                 Date{2026, 0, 1}, Date{2026, 1, 257}, Date{32768, 1, 1}})
                reject({.query = {since(Value{d})}}, Error::invalid_date);
            for (auto t : {TimeOfDay{0}, TimeOfDay::hms(14, 30), TimeOfDay{86'399'999'999'999}})
                EXPECT_EQ(analyze_value(Value{t}).type, ResultType{time_of_day});
            for (auto t : {TimeOfDay{-1}, TimeOfDay{86'400'000'000'000}, TimeOfDay::hms(24, 0),
                           TimeOfDay::hms(12, 60), TimeOfDay::hms(23, 59, 60), TimeOfDay::hms(0, 0, 0, 1'000'000'000)})
                reject({.query = {since(Value{t})}}, Error::invalid_time_of_day);
            const LocalDateTime local{{2024, 2, 29}, TimeOfDay::hms(14, 30)};
            EXPECT_EQ(analyze_value(Value{local}).type, ResultType{timestamp});
            reject({.query = {since(Value{LocalDateTime{local.date, local.time, -1440}})}}, Error::invalid_offset);
            const Value day{local.date}, tod{local.time};
            const auto pairs = op(list, op(tuple, day, tod), op(tuple, Value{nullptr}, tod));
            EXPECT_TRUE(analyze_value(op(equal, op(first, pairs), op(tuple, day, tod))).type.nullable);
            reject_value(op(list, day, Value{Timestamp{0}}), Error::type_mismatch, list);
            reject_value(op(list, op(tuple, tod), op(tuple, Value{Timestamp{0}})), Error::type_mismatch, list);
            const auto events = subquery({});
            const auto times = field_of(events, Field::time);
            EXPECT_TRUE(analyze_value(op(extract_date, times)).source_id);
            EXPECT_EQ(analyze_value(op(extract_tod, op(first, times))).type, (ResultType{time_of_day, true}));
        }

        TEST(WeaveQLSemantic, W32_F_CompatibilityAndScope)
        {
            const Value d{Date{2026, 12, 1}}, t{TimeOfDay{0}};
            for (const auto& x : {d, t}) {
                for (const auto& y : {Value{1}, Value{1.0}, Value{"date"}, Value{Severity::info}, Value{Duration{0}}})
                    reject_value(op(equal, x, y), Error::type_mismatch, equal);
                for (auto code : {add, subtract, multiply, divide})
                    reject_value(op(code, x, x), Error::type_mismatch, code);
                reject_value(op(add, x, Value{Duration{0}}), Error::type_mismatch, add);
            }
            reject_value(op(less, d, t), Error::type_mismatch, less);
            reject_value(op(extract_date, t), Error::type_mismatch, extract_date);
            for (auto term : {since(t), op(equal, Field::time, t), op(equal, Field::received_ns, d),
                              op(equal, op(extract_tod, Field::time), t),
                              op(equal, op(add, Field::time, Value{Duration{1}}), d),
                              op(logical_or, since(d), since(t)),
                              op(equal, Field::time, op(extract_date, op(first, field_of(subquery({}), Field::time))))})
                reject({.query = {term}}, Error::missing_time_lower_bound);
            const auto result = analyze_main(op(equal, d, op(extract_date, Field::time)));
            EXPECT_TRUE(result.time_scope.lower.at(0).calendar);
            EXPECT_TRUE(result.time_scope.upper.at(0).calendar);
            EXPECT_FALSE(analyze_main(since(Value{LocalDateTime{{2026, 1, 1}, {0}}})).time_scope.lower.at(0).calendar);
        }

        TEST(WeaveQLSemantic, W33_B_OffsetLimitsAndPrecision)
        {
            const LocalDateTime local{{2026,12,1}, TimeOfDay::hms(14,30,0,123)};
            constexpr auto base = 1'796'135'400'000'000'123LL;
            constexpr auto minute = 60'000'000'000LL;
            for (int minutes : {-1439, -330, -300, 0, 60, 120, 330, 345, 1439}) {
                SCOPED_TRACE(minutes);
                const calendar::Offset offset{minutes};
                const auto instant = offset.resolve(local);
                EXPECT_EQ(instant.ns, base - minutes * minute);
                EXPECT_EQ(offset.local(instant).tod, local.time.ns);
                EXPECT_EQ(offset.local(instant).day, calendar::number(local.date));
                EXPECT_EQ(offset.resolve({local.date, local.time, 0}).ns, base);
                EXPECT_EQ(offset.resolve({local.date, local.time, 120}).ns, base - 120 * minute);
                EXPECT_EQ(offset.resolve({local.date, local.time, -300}).ns, base + 300 * minute);
                EXPECT_EQ(analyze_value(Value{LocalDateTime{local.date, local.time, minutes}}).type, ResultType{timestamp});
            }
            for (int v : {std::numeric_limits<int>::min(), -1440, 1440, std::numeric_limits<int>::max()})
                reject({.query = {since(Value{LocalDateTime{local.date, local.time, v}})}}, Error::invalid_offset);
        }

        TEST(WeaveQLSemantic, W33_D_CalendarDayLengths)
        {
            constexpr auto day = 86'400'000'000'000LL;
            for (int minutes : {-1439, -300, 0, 60, 345, 1439}) {
                const calendar::Offset offset{minutes};
                const auto midnight = [&](Date d) {
                    const auto boundary = offset.cut(calendar::number(d));
                    EXPECT_EQ(boundary.kind, calendar::Cut::finite);
                    return boundary.instant.ns;
                };
                EXPECT_EQ(midnight({2026,3,30}) - midnight({2026,3,29}), day);
                EXPECT_EQ(midnight({2026,10,26}) - midnight({2026,10,25}), day);
                EXPECT_EQ(midnight({2024,3,1}) - midnight({2024,2,28}), 2 * day);
                EXPECT_EQ(midnight({2025,3,1}) - midnight({2025,2,28}), day);
                EXPECT_EQ(midnight({2027,1,1}) - midnight({2026,12,31}), day);
            }
        }

    } // namespace

} // namespace logweaver::impl::query
