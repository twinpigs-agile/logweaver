// File: tests/query/test_ir.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../include/logweaver/logger.hpp"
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

        Field event_field(const Expression& expression)
        {
            return std::get<Field>(std::get<FieldRef>(expression));
        }

        template<class T>
        const T& literal(const Expression& expression)
        {
            return std::get<T>(std::get<Value>(expression));
        }


        TEST(WeaveQL, MainAndNestedQueriesHaveDifferentShapes)
        {
            const Program program{.query = {Value{true}}};
            EXPECT_TRUE(program.bindings.empty());
            EXPECT_TRUE(literal<bool>(program.query.predicate));
            const Query nested;
            EXPECT_FALSE(nested.predicate);
            EXPECT_TRUE(nested.order_by.empty());
            EXPECT_FALSE(nested.limit);
            EXPECT_EQ(Query{.limit = 0}.limit, 0u);
        }


        TEST(WeaveQL, EveryEventFieldIsADistinctExpression)
        {
            constexpr std::array fields{
                Field::storage_id, Field::counter, Field::record_crc, Field::ring, Field::received_ns,
                Field::time_base, Field::monotonic_ns, Field::time, Field::hostname, Field::process,
                Field::pid, Field::tid, Field::severity, Field::tag, Field::message, Field::format, Field::blob,
                Field::utc_offset, Field::local_time
            };
            std::set<Field> seen;
            for (const auto field : fields) {
                EXPECT_EQ(event_field(field), field);
                EXPECT_TRUE(seen.insert(field).second);
            }
            const auto& schema = event_schema();
            ASSERT_EQ(schema.fields.size(), fields.size());
            for (std::size_t i = 0; i < fields.size(); ++i)
                EXPECT_EQ(std::get<Field>(schema.fields[i].name), fields[i]);
        }


        TEST(WeaveQL, LiteralsPreserveTypesBytesAndOwnership)
        {
            constexpr auto low = std::numeric_limits<std::int64_t>::min();
            constexpr auto high = std::numeric_limits<std::int64_t>::max();
            constexpr Uuid uuid{0xfedcba9876543210ULL, 0x0123456789abcdefULL};
            auto text = "before\0after\0"s;
            Binary data{std::byte{0}, std::byte{255}, std::byte{0}};
            const auto expression = op(tuple, Field::tag, Value{nullptr}, Value{false}, Value{true},
                                       Value{low}, Value{high}, Value{0.125}, Value{text}, Value{uuid},
                                       Value{data}, Value{""}, Value{Binary{}});
            text.clear();
            data.clear();
            const auto& args = operands(expression, tuple, 12);
            EXPECT_EQ(event_field(args.at(0)), Field::tag);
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
            constexpr QueryContext context{Timestamp{150}};
            static_assert(context.now.ns == 150);
            const Query query{.predicate = op(logical_and,
                op(greater_equal, Field::time, Value{Timestamp{-100}}),
                op(less, Field::time, Value{Timestamp{200}}))};
            const auto& range = operands(query.predicate.value(), logical_and, 2);
            const auto& lower_bound = operands(range.at(0), greater_equal, 2);
            const auto& upper_bound = operands(range.at(1), less, 2);
            EXPECT_EQ(event_field(lower_bound.at(0)), Field::time);
            EXPECT_EQ(event_field(upper_bound.at(0)), Field::time);
            EXPECT_EQ(literal<Timestamp>(lower_bound.at(1)).ns, -100);
            EXPECT_EQ(literal<Timestamp>(upper_bound.at(1)).ns, 200);
        }


        TEST(WeaveQL, TimeArithmeticUsesFieldsAndNamedVariables)
        {
            const Query query{.predicate = op(logical_and,
                op(greater, op(subtract, Field::received_ns, Field::time), Value{Duration{1'000'000}}),
                op(greater_equal, Field::time, op(subtract, Variable{"NOW"}, Value{Duration{300'000'000'000LL}})),
                op(not_equal, Field::pid, Field::tid))};

            const auto& clauses = operands(query.predicate.value(), logical_and, 3);
            const auto& lag = operands(clauses.at(0), greater, 2);
            const auto& difference = operands(lag.at(0), subtract, 2);
            EXPECT_EQ(event_field(difference.at(0)), Field::received_ns);
            EXPECT_EQ(event_field(difference.at(1)), Field::time);
            EXPECT_EQ(literal<Duration>(lag.at(1)).ns, 1'000'000);
            const auto& time = operands(clauses.at(1), greater_equal, 2);
            EXPECT_EQ(event_field(time.at(0)), Field::time);
            const auto& threshold = operands(time.at(1), subtract, 2);
            EXPECT_EQ(std::get<Variable>(threshold.at(0)).name, "NOW");
            EXPECT_EQ(literal<Duration>(threshold.at(1)).ns, 300'000'000'000LL);
            const auto& comparison = operands(clauses.at(2), not_equal, 2);
            EXPECT_EQ(event_field(comparison.at(0)), Field::pid);
            EXPECT_EQ(event_field(comparison.at(1)), Field::tid);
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
            EXPECT_EQ(event_field(operands(alternatives.at(0), is_null, 1).at(0)), Field::blob);
            const auto& search = operands(operands(alternatives.at(1), logical_not, 1).at(0), contains, 2);
            EXPECT_EQ(event_field(operands(search.at(0), lower, 1).at(0)), Field::message);
            EXPECT_EQ(literal<std::string>(search.at(1)), "ignore");
            const auto& all = operands(alternatives.at(2), logical_and, 3);
            EXPECT_EQ(event_field(operands(all.at(0), is_not_null, 1).at(0)), Field::format);
            EXPECT_EQ(literal<std::string>(operands(all.at(1), starts_with, 2).at(1)), "net");
            const auto& size = operands(all.at(2), greater, 2);
            EXPECT_EQ(event_field(operands(size.at(0), length, 1).at(0)), Field::blob);
            EXPECT_EQ(literal<std::int64_t>(size.at(1)), 64);
        }


        TEST(WeaveQL, MembershipUsesAnOrderedLimitedFieldCollection)
        {
            Query recent{.predicate = op(greater_equal, Field::severity, NamedConstant{"error"}),
                         .order_by = {{Field::time, Direction::descending}, {Field::process}}, .limit = 10};
            const auto query = op(in, Field::pid, field_of(subquery(recent), Field::pid));
            recent.predicate.reset();
            const auto& access = std::get<FieldAccess>(operands(query, in, 2).at(1));
            const auto& nested = *std::get<Subquery>(*access.source);
            ASSERT_EQ(nested.order_by.size(), 2u);
            EXPECT_EQ(nested.order_by[0].direction, Direction::descending);
            EXPECT_EQ(nested.order_by[1].direction, Direction::ascending);
            EXPECT_EQ(event_field(nested.order_by[1].expression), Field::process);
            EXPECT_EQ(nested.limit, 10u);
            EXPECT_EQ(std::get<NamedConstant>(operands(*nested.predicate, greater_equal, 2)[1]).name, "error");
        }


        TEST(WeaveQL, FieldsCanReferToSelectedEventsOrWholeCollections)
        {
            const auto events = subquery(Query{.order_by = {{Field::counter}}, .limit = 1});
            for (const auto opcode : {first, last, single}) {
                const auto projection = field_of(op(opcode, events), Field::message);
                const auto& access = std::get<FieldAccess>(projection);
                EXPECT_EQ(std::get<Field>(access.field), Field::message);
                ASSERT_TRUE(access.source);
                const auto& args = operands(*access.source, opcode, 1);
                EXPECT_EQ(std::get<Subquery>(args.at(0))->limit, 1u);
            }

            const auto counters = field_of(Variable{"errors"}, Field::counter);
            const auto& access = std::get<FieldAccess>(counters);
            EXPECT_EQ(std::get<Field>(access.field), Field::counter);
            ASSERT_TRUE(access.source);
            EXPECT_EQ(std::get<Variable>(*access.source).name, "errors");
        }


        TEST(WeaveQL, CopiesOwnMutableValuesAndShareImmutableTargets)
        {
            Program copy;
            {
                Program original{
                    .bindings = {{"bytes", Value{Binary{std::byte{42}}}},
                                 {"events", subquery({.predicate = op(equal, Field::pid, Value{7})})},
                                 {"latest", op(last, Variable{"events"})}},
                    .query = {ComparisonChain{{Value{Timestamp{-10}}, Field::time, Variable{"NOW"}},
                                              {less_equal, less}}}
                };
                copy = original;
                EXPECT_EQ(std::get<Subquery>(copy.bindings[1].expression),
                          std::get<Subquery>(original.bindings[1].expression));
                std::get<Binary>(std::get<Value>(original.bindings[0].expression)).clear();
                std::get<ComparisonChain>(original.query.predicate).operands.clear();
                original.bindings.clear();
            }
            auto moved = std::move(copy);
            EXPECT_EQ(literal<Binary>(moved.bindings[0].expression), Binary{std::byte{42}});
            const auto& nested = std::get<Subquery>(moved.bindings[1].expression);
            EXPECT_EQ(literal<std::int64_t>(operands(*nested->predicate, equal, 2).at(1)), 7);
            EXPECT_EQ(std::get<Variable>(operands(moved.bindings[2].expression, last, 1).at(0)).name, "events");
            const auto& chain = std::get<ComparisonChain>(moved.query.predicate);
            EXPECT_EQ(chain.operands.size(), 3u);
            EXPECT_EQ(chain.operators, (std::vector<Opcode>{less_equal, less}));
        }


        TEST(WeaveQL, MembershipPreservesLiteralAndComputedLists)
        {
            const auto severity = op(not_in, Field::severity, op(list,
                Value{Severity::debug},
                Value{Severity::trace},
                Value{Severity::info}));
            const auto& exclusion = operands(severity, not_in, 2);
            EXPECT_EQ(event_field(exclusion.at(0)), Field::severity);
            const auto& levels = operands(exclusion.at(1), list, 3);
            EXPECT_EQ(literal<Severity>(levels.at(0)), Severity::debug);
            EXPECT_EQ(literal<Severity>(levels.at(1)), Severity::trace);
            EXPECT_EQ(literal<Severity>(levels.at(2)), Severity::info);

            const auto host = op(in, Field::hostname, op(list, Value{"server1"}, Value{"server2"}));
            const auto& hosts = operands(operands(host, in, 2).at(1), list, 2);
            EXPECT_EQ(literal<std::string>(hosts.at(0)), "server1");
            EXPECT_EQ(literal<std::string>(hosts.at(1)), "server2");

            const auto pid = op(in, Field::pid, op(list, Variable{"pid1"}, Variable{"pid2"},
                                                    field_of(Variable{"failure"}, Field::pid)));
            const auto& ids = operands(operands(pid, in, 2).at(1), list, 3);
            EXPECT_EQ(std::get<Variable>(ids.at(0)).name, "pid1");
            EXPECT_EQ(std::get<Variable>(ids.at(1)).name, "pid2");
            const auto& access = std::get<FieldAccess>(ids.at(2));
            ASSERT_TRUE(access.source);
            EXPECT_EQ(std::get<Variable>(*access.source).name, "failure");
            EXPECT_EQ(std::get<Field>(access.field), Field::pid);
        }


        TEST(WeaveQL, HeterogeneousTuplesSupportEqualityAndMembership)
        {
            const auto key = op(tuple, Field::hostname, Field::pid);
            const auto server = op(tuple, Value{"server1"}, Value{1234});
            const auto comparison = op(equal, key, server);
            const auto& sides = operands(comparison, equal, 2);
            const auto& fields = operands(sides.at(0), tuple, 2);
            EXPECT_EQ(event_field(fields.at(0)), Field::hostname);
            EXPECT_EQ(event_field(fields.at(1)), Field::pid);
            const auto& pair = operands(sides.at(1), tuple, 2);
            EXPECT_EQ(literal<std::string>(pair.at(0)), "server1");
            EXPECT_EQ(literal<std::int64_t>(pair.at(1)), 1234);

            const auto candidates = op(list, server, op(tuple, Value{"server2"}, Value{5678}));
            const auto source = subquery({});
            const auto keys = op(tuple, field_of(source, Field::hostname), field_of(source, Field::pid));
            for (const auto opcode : {in, not_in}) {
                const auto test = op(opcode, key, candidates);
                const auto& args = operands(test, opcode, 2);
                const auto& rows = operands(args.at(1), list, 2);
                EXPECT_EQ(literal<std::string>(operands(rows.at(0), tuple, 2).at(0)), "server1");
                const auto& second = operands(rows.at(1), tuple, 2);
                EXPECT_EQ(literal<std::string>(second.at(0)), "server2");
                EXPECT_EQ(literal<std::int64_t>(second.at(1)), 5678);

                const auto with_query = op(opcode, key, keys);
                const auto& rhs = operands(operands(with_query, opcode, 2).at(1), tuple, 2);
                EXPECT_EQ(std::get<Field>(std::get<FieldAccess>(rhs[0]).field), Field::hostname);
                EXPECT_EQ(std::get<Field>(std::get<FieldAccess>(rhs[1]).field), Field::pid);
                EXPECT_EQ(std::get<Subquery>(*std::get<FieldAccess>(rhs[0]).source),
                          std::get<Subquery>(*std::get<FieldAccess>(rhs[1]).source));
            }
        }


        TEST(WeaveQL, NestedListsPreserveComputedElementsAndEmptyGroups)
        {
            auto groups = op(list, op(list, Variable{"pid1"}, op(add, Field::pid, Value{1})), op(list));
            auto copy = groups;
            std::get<Operation>(groups).operands.clear();
            const auto excluded = op(not_in, Variable{"pair"}, std::move(copy));
            const auto& lists = operands(operands(excluded, not_in, 2).at(1), list, 2);
            const auto& ids = operands(lists.at(0), list, 2);
            EXPECT_EQ(std::get<Variable>(ids.at(0)).name, "pid1");
            const auto& addition = operands(ids.at(1), add, 2);
            EXPECT_EQ(event_field(addition.at(0)), Field::pid);
            EXPECT_EQ(literal<std::int64_t>(addition.at(1)), 1);
            EXPECT_TRUE(operands(lists.at(1), list, 0).empty());
        }


        TEST(WeaveQL, FieldNamesAreDistinctFromLiteralsVariablesAndPredefinedFields)
        {
            const auto expression = op(tuple, NamedField{"tag"}, Value{"tag"}, Variable{"tag"}, Field::tag);
            const auto& args = operands(expression, tuple, 4);
            EXPECT_EQ(std::get<NamedField>(std::get<FieldRef>(args.at(0))).name, "tag");
            EXPECT_EQ(literal<std::string>(args.at(1)), "tag");
            EXPECT_EQ(std::get<Variable>(args.at(2)).name, "tag");
            EXPECT_EQ(event_field(args.at(3)), Field::tag);
        }


        TEST(WeaveQL, TupleComparisonPreservesCursorKeyOrder)
        {
            const auto after = op(greater,
                op(tuple, Field::time, Field::storage_id, Field::counter),
                op(tuple, Variable{"time"}, Variable{"storage"}, Variable{"counter"}));
            const auto& sides = operands(after, greater, 2);
            const auto& key = operands(sides.at(0), tuple, 3);
            const auto& cursor = operands(sides.at(1), tuple, 3);
            EXPECT_EQ(event_field(key.at(0)), Field::time);
            EXPECT_EQ(event_field(key.at(1)), Field::storage_id);
            EXPECT_EQ(event_field(key.at(2)), Field::counter);
            EXPECT_EQ(std::get<Variable>(cursor.at(0)).name, "time");
            EXPECT_EQ(std::get<Variable>(cursor.at(1)).name, "storage");
            EXPECT_EQ(std::get<Variable>(cursor.at(2)).name, "counter");
        }


        // A consumer can walk every expression alternative without a visitor base class.
        struct Walk {
            std::vector<Opcode> operations;
            std::vector<FieldRef> fields;
            std::vector<std::string> names;
            std::vector<Value> literals;
            std::size_t queries{};

            void operator()(const Value& literal) { literals.push_back(literal); }
            void operator()(const FieldRef& field) { fields.push_back(field); }
            void operator()(const Variable& variable) { names.push_back(variable.name); }

            void operator()(const NamedConstant& constant) { names.push_back(constant.name); }

            void operator()(const ComparisonChain& chain)
            {
                for (const auto& arg : chain.operands)
                    std::visit(*this, arg);
            }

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
                if (query->predicate)
                    std::visit(*this, *query->predicate);
                for (const auto& ordering : query->order_by)
                    std::visit(*this, ordering.expression);
            }
        };


        TEST(WeaveQL, VisitNestedChainsListsTuplesAndExistence)
        {
            auto rows = op(list, op(tuple, op(list, Value{1}, Value{2}), op(tuple, Value{"a"}, Value{true})),
                                 op(tuple, op(list), op(tuple, Value{"b"}, Value{false})));
            auto nested = subquery({.predicate = op(in, field_of(op(first, Variable{"events"}), Field::pid), rows)});
            for (int i = 0; i < 5; ++i)
                nested = subquery({.predicate = op(exists, std::move(nested))});
            const auto root = subquery({
                .predicate = op(logical_and, op(exists, nested),
                    ComparisonChain{{NamedConstant{"error"}, Field::severity, NamedConstant{"fatal"}},
                                    {less_equal, less_equal}}),
                .order_by = {{op(Opcode::abs, op(subtract, Field::pid, Field::tid))}}
            });
            std::get<Operation>(rows).operands.clear();
            Walk walk;
            std::visit(walk, root);
            EXPECT_EQ(walk.queries, 7u);
            EXPECT_EQ(walk.operations, (std::vector<Opcode>{logical_and, exists, exists, exists, exists, exists,
                exists, in, first, list, tuple, list, tuple, tuple, list, tuple, Opcode::abs, subtract}));
            EXPECT_EQ(walk.fields, (std::vector<FieldRef>{Field::pid, Field::severity, Field::pid, Field::tid}));
            EXPECT_EQ(walk.names, (std::vector<std::string>{"events", "error", "fatal"}));
            EXPECT_EQ(walk.literals, (std::vector<Value>{Value{1}, Value{2}, Value{"a"}, Value{true},
                                                        Value{"b"}, Value{false}}));
        }

    } // namespace

} // namespace logweaver::impl::query
