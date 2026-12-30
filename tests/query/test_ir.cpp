// File: tests/query/test_ir.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/query/context.hpp"
#include "../../src/query/ir.hpp"

#include <gtest/gtest.h>

#include <array>
#include <limits>
#include <set>
#include <type_traits>


namespace logweaver::impl::query {

    namespace {

        using namespace std::string_literals;
        using enum Opcode;

        static_assert(std::is_copy_constructible_v<Program> && std::is_copy_assignable_v<Program>);
        static_assert(std::is_nothrow_move_constructible_v<Expression>);
        static_assert(std::is_nothrow_move_constructible_v<Program>);
        static_assert(!std::is_default_constructible_v<QueryContext>);

        const auto& operands(const Expression& expression, Opcode expected, std::size_t size)
        {
            const auto& operation = std::get<Operation>(expression);
            EXPECT_EQ(operation.opcode, expected);
            EXPECT_EQ(operation.operands.size(), size);
            return operation.operands;
        }

        template<class T>
        const T& literal(const Expression& expression)
        {
            return std::get<T>(std::get<Value>(expression));
        }


        TEST(WeaveQL, DefaultQueryUsesAllEventsAndFields)
        {
            const Program program;
            EXPECT_TRUE(program.bindings.empty());
            const auto& query = program.query;
            EXPECT_FALSE(query.from);
            EXPECT_TRUE(query.select.empty());
            EXPECT_FALSE(query.where);
            EXPECT_TRUE(query.group_by.empty());
            EXPECT_FALSE(query.having);
            EXPECT_TRUE(query.order_by.empty());
            EXPECT_FALSE(query.limit);
            EXPECT_EQ(Query{.limit = 0}.limit, 0u);
        }


        TEST(WeaveQL, EveryEventFieldIsADistinctExpression)
        {
            constexpr std::array fields{
                Field::storage_id, Field::counter, Field::record_crc, Field::ring, Field::received_ns,
                Field::time_base, Field::monotonic_ns, Field::utc_ns, Field::hostname, Field::process,
                Field::pid, Field::tid, Field::severity, Field::tag, Field::message, Field::format, Field::blob
            };
            Query query;
            for (const auto field : fields)
                query.select.push_back({field, std::nullopt});
            std::set<Field> seen;
            for (std::size_t i = 0; i < fields.size(); ++i) {
                const auto& projection = query.select[i];
                EXPECT_FALSE(projection.alias);
                EXPECT_EQ(std::get<Field>(projection.expression), fields[i]);
                EXPECT_TRUE(seen.insert(fields[i]).second);
            }

            const std::set types{ResultType::scalar, ResultType::event,
                                 ResultType::value_collection, ResultType::event_collection};
            EXPECT_EQ(types.size(), 4u);
        }


        TEST(WeaveQL, LiteralsPreserveTypesBytesAndOwnership)
        {
            constexpr auto low = std::numeric_limits<std::int64_t>::min();
            constexpr auto high = std::numeric_limits<std::int64_t>::max();
            constexpr Uuid uuid{0xfedcba9876543210ULL, 0x0123456789abcdefULL};
            auto text = "before\0after\0"s;
            Binary data{std::byte{0}, std::byte{255}, std::byte{0}};
            const auto expression = op(in, Field::tag, Value{nullptr}, Value{false}, Value{true},
                                       Value{low}, Value{high}, Value{0.125}, Value{text}, Value{uuid},
                                       Value{data}, Value{""}, Value{Binary{}});
            text.clear();
            data.clear();
            const auto& args = operands(expression, in, 12);
            EXPECT_EQ(std::get<Field>(args.at(0)), Field::tag);
            EXPECT_TRUE(std::holds_alternative<std::nullptr_t>(std::get<Value>(args.at(1))));
            EXPECT_FALSE(literal<bool>(args.at(2)));
            EXPECT_TRUE(literal<bool>(args.at(3)));
            EXPECT_EQ(literal<std::int64_t>(args.at(4)), low);
            EXPECT_EQ(literal<std::int64_t>(args.at(5)), high);
            EXPECT_DOUBLE_EQ(literal<double>(args.at(6)), 0.125);
            EXPECT_EQ(literal<std::string>(args.at(7)), "before\0after\0"s);
            EXPECT_EQ(literal<Uuid>(args.at(8)), uuid);
            EXPECT_EQ(literal<Binary>(args.at(9)), (Binary{std::byte{0}, std::byte{255}, std::byte{0}}));
            EXPECT_TRUE(literal<std::string>(args.at(10)).empty());
            EXPECT_TRUE(literal<Binary>(args.at(11)).empty());
        }


        TEST(WeaveQL, HalfOpenUtcPredicateAndExecutionContextAreIndependent)
        {
            constexpr QueryContext bounded{-100, 200, 150};
            constexpr QueryContext unbounded{0, std::nullopt, std::numeric_limits<std::int64_t>::max()};
            static_assert(bounded.from_ns == -100 && bounded.to_ns == 200 && bounded.now_ns == 150);
            static_assert(!unbounded.to_ns && unbounded.now_ns > bounded.now_ns);

            const Query query{.where = op(logical_and,
                op(greater_equal, Field::utc_ns, Value{bounded.from_ns}),
                op(less, Field::utc_ns, Value{*bounded.to_ns}))};
            const auto& range = operands(query.where.value(), logical_and, 2);
            const auto& lower_bound = operands(range.at(0), greater_equal, 2);
            const auto& upper_bound = operands(range.at(1), less, 2);
            EXPECT_EQ(std::get<Field>(lower_bound.at(0)), Field::utc_ns);
            EXPECT_EQ(std::get<Field>(upper_bound.at(0)), Field::utc_ns);
            EXPECT_EQ(literal<std::int64_t>(lower_bound.at(1)), -100);
            EXPECT_EQ(literal<std::int64_t>(upper_bound.at(1)), 200);
        }


        TEST(WeaveQL, TimeArithmeticUsesFieldsAndNamedVariables)
        {
            const Query query{.where = op(logical_and,
                op(greater, op(subtract, Field::received_ns, Field::utc_ns), Value{1'000'000}),
                op(greater_equal, Field::utc_ns, op(subtract, Variable{"NOW"}, Value{300'000'000'000LL})),
                op(not_equal, Field::pid, Field::tid))};

            const auto& clauses = operands(query.where.value(), logical_and, 3);
            const auto& lag = operands(clauses.at(0), greater, 2);
            const auto& difference = operands(lag.at(0), subtract, 2);
            EXPECT_EQ(std::get<Field>(difference.at(0)), Field::received_ns);
            EXPECT_EQ(std::get<Field>(difference.at(1)), Field::utc_ns);
            EXPECT_EQ(literal<std::int64_t>(lag.at(1)), 1'000'000);
            const auto& time = operands(clauses.at(1), greater_equal, 2);
            EXPECT_EQ(std::get<Field>(time.at(0)), Field::utc_ns);
            const auto& threshold = operands(time.at(1), subtract, 2);
            EXPECT_EQ(std::get<Variable>(threshold.at(0)).name, "NOW");
            EXPECT_EQ(literal<std::int64_t>(threshold.at(1)), 300'000'000'000LL);
            const auto& comparison = operands(clauses.at(2), not_equal, 2);
            EXPECT_EQ(std::get<Field>(comparison.at(0)), Field::pid);
            EXPECT_EQ(std::get<Field>(comparison.at(1)), Field::tid);
        }


        TEST(WeaveQL, NestedFunctionsAndVariadicPredicatesPreserveOperandOrder)
        {
            const auto predicate = op(logical_or,
                op(is_null, Field::blob),
                op(logical_not, op(contains, op(lower, Field::message), Value{"ignore"})),
                op(logical_and, op(is_not_null, Field::format),
                   op(starts_with, Field::tag, Value{"net"}),
                   op(greater, op(length, Field::blob), Value{64})));

            const auto& alternatives = operands(predicate, logical_or, 3);
            EXPECT_EQ(std::get<Field>(operands(alternatives.at(0), is_null, 1).at(0)), Field::blob);
            const auto& search = operands(operands(alternatives.at(1), logical_not, 1).at(0), contains, 2);
            EXPECT_EQ(std::get<Field>(operands(search.at(0), lower, 1).at(0)), Field::message);
            EXPECT_EQ(literal<std::string>(search.at(1)), "ignore");
            const auto& all = operands(alternatives.at(2), logical_and, 3);
            EXPECT_EQ(std::get<Field>(operands(all.at(0), is_not_null, 1).at(0)), Field::format);
            EXPECT_EQ(literal<std::string>(operands(all.at(1), starts_with, 2).at(1)), "net");
            const auto& size = operands(all.at(2), greater, 2);
            EXPECT_EQ(std::get<Field>(operands(size.at(0), length, 1).at(0)), Field::blob);
            EXPECT_EQ(literal<std::int64_t>(size.at(1)), 64);
        }


        TEST(WeaveQL, ComputedProjectionsGroupsHavingOrderingAndLimit)
        {
            const auto lag = op(subtract, Field::received_ns, Field::utc_ns);
            const Query query{
                .select = {{Field::process, std::nullopt},
                           {op(Opcode::round, op(divide, op(avg, lag), Value{1'000'000.0})), "mean_ms"},
                           {op(count), "total"}},
                .group_by = {Field::process, op(lower, Field::hostname)},
                .having = op(greater, op(count), Value{10}),
                .order_by = {{op(avg, lag), Direction::descending}, {Field::process}},
                .limit = 100
            };

            ASSERT_EQ(query.select.size(), 3u);
            EXPECT_FALSE(query.select[0].alias);
            EXPECT_EQ(query.select[1].alias, "mean_ms");
            const auto& rounded = operands(query.select[1].expression, Opcode::round, 1);
            const auto& division = operands(rounded.at(0), divide, 2);
            const auto& mean = operands(division.at(0), avg, 1);
            EXPECT_EQ(std::get<Field>(operands(mean.at(0), subtract, 2).at(0)), Field::received_ns);
            EXPECT_DOUBLE_EQ(literal<double>(division.at(1)), 1'000'000.0);
            EXPECT_EQ(query.select[2].alias, "total");
            EXPECT_TRUE(operands(query.select[2].expression, count, 0).empty());
            ASSERT_EQ(query.group_by.size(), 2u);
            EXPECT_EQ(std::get<Field>(query.group_by[0]), Field::process);
            EXPECT_EQ(std::get<Field>(operands(query.group_by[1], lower, 1).at(0)), Field::hostname);
            const auto& having = operands(query.having.value(), greater, 2);
            EXPECT_TRUE(operands(having.at(0), count, 0).empty());
            EXPECT_EQ(literal<std::int64_t>(having.at(1)), 10);
            ASSERT_EQ(query.order_by.size(), 2u);
            EXPECT_EQ(query.order_by[0].direction, Direction::descending);
            EXPECT_EQ(query.order_by[1].direction, Direction::ascending);
            EXPECT_EQ(std::get<Field>(query.order_by[1].expression), Field::process);
            EXPECT_EQ(query.limit, 100u);
        }


        TEST(WeaveQL, MembershipUsesProjectedSubquery)
        {
            Query processes{
                .select = {{Field::pid, "process_id"}},
                .where = op(equal, Field::tag, Value{"network"})
            };
            const Query query{.where = op(in, Field::pid, subquery(processes))};
            processes.select.clear();
            processes.where.reset();

            const auto& args = operands(query.where.value(), in, 2);
            EXPECT_EQ(std::get<Field>(args.at(0)), Field::pid);
            const auto& nested = std::get<Subquery>(args.at(1));
            ASSERT_TRUE(nested);
            ASSERT_EQ(nested->select.size(), 1u);
            EXPECT_EQ(std::get<Field>(nested->select[0].expression), Field::pid);
            EXPECT_EQ(nested->select[0].alias, "process_id");
            EXPECT_EQ(literal<std::string>(operands(nested->where.value(), equal, 2).at(1)), "network");
        }


        TEST(WeaveQL, FieldsCanReferToSelectedEventsOrWholeCollections)
        {
            const auto events = subquery(Query{.order_by = {{Field::counter}}, .limit = 1});
            for (const auto opcode : {first, last, single}) {
                const auto projection = field_of(op(opcode, events), Field::message);
                const auto& access = std::get<FieldAccess>(projection);
                EXPECT_EQ(access.field, Field::message);
                ASSERT_TRUE(access.source);
                const auto& args = operands(*access.source, opcode, 1);
                EXPECT_EQ(std::get<Subquery>(args.at(0))->limit, 1u);
            }

            const auto counters = field_of(Variable{"errors"}, Field::counter);
            const auto& access = std::get<FieldAccess>(counters);
            EXPECT_EQ(access.field, Field::counter);
            ASSERT_TRUE(access.source);
            EXPECT_EQ(std::get<Variable>(*access.source).name, "errors");
        }


        TEST(WeaveQL, BindingsCanReferenceOtherBindingsAndSupplyTheSource)
        {
            const Program program{
                .bindings = {
                    {"errors", subquery(Query{.where = op(equal, Field::severity, Value{3})})},
                    {"latest", op(last, Variable{"errors"})},
                    {"boundary", field_of(Variable{"latest"}, Field::counter)}
                },
                .query = {
                    .from = Variable{"errors"},
                    .where = op(less, Field::counter, Variable{"boundary"}),
                    .order_by = {{Field::counter, Direction::descending}},
                    .limit = 50
                }
            };

            ASSERT_EQ(program.bindings.size(), 3u);
            const auto& latest = operands(program.bindings[1].expression, last, 1);
            EXPECT_EQ(std::get<Variable>(latest.at(0)).name, program.bindings[0].name);
            const auto& access = std::get<FieldAccess>(program.bindings[2].expression);
            EXPECT_EQ(std::get<Variable>(*access.source).name, program.bindings[1].name);
            EXPECT_EQ(std::get<Variable>(program.query.from.value()).name, program.bindings[0].name);
            const auto& filter = operands(program.query.where.value(), less, 2);
            EXPECT_EQ(std::get<Variable>(filter.at(1)).name, program.bindings[2].name);
        }


        TEST(WeaveQL, CopiesOwnMutableValuesAndMovesKeepNestedObjectsAlive)
        {
            Program copy;
            {
                Program original{
                    .bindings = {{"bytes", Value{Binary{std::byte{42}}}}},
                    .query = {
                        .from = subquery(Query{.where = op(equal, Field::pid, Value{7})}),
                        .select = {{field_of(op(first, Variable{"recent"}), Field::tag), "name"}},
                        .where = op(equal, Field::tag, Value{"original"})
                    }
                };
                auto constructed = original;
                copy = constructed;
                original.bindings.clear();
                std::get<Binary>(std::get<Value>(constructed.bindings[0].expression)).clear();
                constructed.query.select[0].alias = "other";
                std::get<Operation>(*constructed.query.where).operands.clear();
                constructed.query.from.reset();
            }

            auto moved = std::move(copy);
            Program result;
            result = std::move(moved);
            ASSERT_EQ(result.bindings.size(), 1u);
            EXPECT_EQ(literal<Binary>(result.bindings[0].expression), Binary{std::byte{42}});
            const auto& nested = std::get<Subquery>(result.query.from.value());
            ASSERT_TRUE(nested);
            EXPECT_EQ(literal<std::int64_t>(operands(nested->where.value(), equal, 2).at(1)), 7);
            EXPECT_EQ(result.query.select.at(0).alias, "name");
            const auto& access = std::get<FieldAccess>(result.query.select.at(0).expression);
            ASSERT_TRUE(access.source);
            EXPECT_EQ(std::get<Variable>(operands(*access.source, first, 1).at(0)).name, "recent");
            EXPECT_EQ(literal<std::string>(operands(result.query.where.value(), equal, 2).at(1)), "original");
        }


        // A consumer can walk every expression alternative without a visitor base class.
        struct Walk {
            std::vector<Opcode> operations;
            std::vector<Field> fields;
            std::vector<std::string> names;
            std::vector<Value> literals;
            std::size_t queries{};

            void operator()(const Value& literal) { literals.push_back(literal); }
            void operator()(Field field) { fields.push_back(field); }
            void operator()(const Variable& variable) { names.push_back(variable.name); }

            void operator()(const Operation& operation)
            {
                operations.push_back(operation.opcode);
                for (const auto& arg : operation.operands)
                    std::visit(*this, arg);
            }

            void operator()(const FieldAccess& access)
            {
                std::visit(*this, *access.source);
                fields.push_back(access.field);
            }

            void operator()(const Subquery& query)
            {
                ++queries;
                if (query->from)
                    std::visit(*this, *query->from);
                for (const auto& projection : query->select)
                    std::visit(*this, projection.expression);
                if (query->where)
                    std::visit(*this, *query->where);
                for (const auto& group : query->group_by)
                    std::visit(*this, group);
                if (query->having)
                    std::visit(*this, *query->having);
                for (const auto& ordering : query->order_by)
                    std::visit(*this, ordering.expression);
            }
        };


        TEST(WeaveQL, VisitTraversesMultipleNestedSourcesAndArbitraryOperands)
        {
            auto source = subquery(Query{.where = op(greater, Field::counter, Variable{"cursor"})});
            for (int i = 0; i < 5; ++i)
                source = subquery(Query{.from = std::move(source), .limit = 100});

            const auto root = subquery(Query{
                .from = std::move(source),
                .select = {{op(Opcode::abs, op(multiply, op(subtract, Field::pid, Field::tid), Value{-2})), "delta"}},
                .where = op(equal, Field::tag, field_of(op(single, Variable{"target"}), Field::tag)),
                .group_by = {Field::pid, Field::tid},
                .having = op(greater, op(count), Value{1}),
                .order_by = {{Field::pid}}
            });
            Walk walk;
            std::visit(walk, root);
            EXPECT_EQ(walk.queries, 7u);
            EXPECT_EQ(walk.operations, (std::vector<Opcode>{
                greater, Opcode::abs, multiply, subtract, equal, single, greater, count}));
            EXPECT_EQ(walk.fields, (std::vector<Field>{Field::counter, Field::pid, Field::tid, Field::tag,
                                                       Field::tag, Field::pid, Field::tid, Field::pid}));
            EXPECT_EQ(walk.names, (std::vector<std::string>{"cursor", "target"}));
            EXPECT_EQ(walk.literals, (std::vector<Value>{Value{-2}, Value{1}}));
        }

    } // namespace

} // namespace logweaver::impl::query
