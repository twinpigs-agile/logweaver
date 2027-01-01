// File: tests/query/test_types.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/query/types.hpp"

#include <gtest/gtest.h>

#include <array>
#include <type_traits>


namespace logweaver::impl::query {

    namespace {

        using enum ScalarType;

        static_assert(std::is_copy_constructible_v<ResultType>);
        static_assert(std::is_nothrow_move_constructible_v<ResultType>);

        TEST(WeaveQL, EventIsAnOrdinaryRecordWithOrderedTypedFields)
        {
            const ResultType event{event_schema()};
            const auto& columns = std::get<RecordType>(event.shape).fields;
            constexpr std::array expected{
                uuid, integer, integer, integer, timestamp, timestamp, duration, timestamp, text,
                text, integer, integer, severity, text, text, text, binary, integer, timestamp
            };
            ASSERT_EQ(columns.size(), expected.size());
            for (std::size_t i = 0; i < expected.size(); ++i)
                EXPECT_EQ(columns[i].type, (ResultType{expected[i], i >= static_cast<std::size_t>(Field::utc_offset)}));

            const auto events = collection_of(event);
            const auto& collection = std::get<SequenceType>(events.shape);
            EXPECT_EQ(collection.kind, SequenceType::Kind::collection);
            ASSERT_TRUE(collection.element);
            EXPECT_EQ(*collection.element, event);
            EXPECT_NE(events, list_of(event));
        }


        TEST(WeaveQL, NullabilityIsIndependentAtEachLevel)
        {
            const ResultType null_value{null};
            const ResultType nullable_number{integer, true};
            EXPECT_NE(null_value, nullable_number);
            EXPECT_NE(nullable_number, ResultType{integer});
            auto nullable_list = list_of({integer});
            nullable_list.nullable = true;
            const auto nullable_elements = list_of(nullable_number);
            EXPECT_NE(nullable_list, nullable_elements);
            EXPECT_FALSE(nullable_elements.nullable);
            EXPECT_EQ(*std::get<SequenceType>(nullable_elements.shape).element, nullable_number);
            EXPECT_FALSE(std::get<SequenceType>(nullable_list.shape).element->nullable);
            EXPECT_EQ(nullable_elements, list_of({integer, true}));
            EXPECT_NE(collection_of(nullable_number), nullable_elements);
        }


        TEST(WeaveQL, RecordTypesOwnNamesAndRetainOrderAcrossCopiesAndMoves)
        {
            std::string alias = "latency";
            ResultType row{RecordType{{
                {Field::hostname, {text}},
                {NamedField{alias}, {integer, true}},
                {NamedField{"rates"}, list_of({real})}
            }}};
            alias.clear();
            auto copy = row;
            const auto records = collection_of(row);
            auto& fields = std::get<RecordType>(row.shape).fields;
            std::get<NamedField>(fields[1].name).name.clear();
            EXPECT_NE(row, copy);
            auto moved = std::move(copy);
            row = moved;
            std::swap(std::get<RecordType>(row.shape).fields[0], std::get<RecordType>(row.shape).fields[1]);
            EXPECT_NE(row, moved);

            const auto& element = *std::get<SequenceType>(records.shape).element;
            EXPECT_EQ(element, moved);
            const auto& columns = std::get<RecordType>(element.shape).fields;
            ASSERT_EQ(columns.size(), 3u);
            EXPECT_EQ(std::get<Field>(columns[0].name), Field::hostname);
            EXPECT_EQ(std::get<NamedField>(columns[1].name).name, "latency");
            EXPECT_EQ(columns[1].type, (ResultType{integer, true}));
            EXPECT_EQ(columns[2].type, list_of({real}));
            EXPECT_EQ(records, collection_of(moved));
        }


        struct TypeWalk {
            std::vector<ScalarType> scalars;
            std::vector<SequenceType::Kind> sequences;
            std::vector<FieldRef> names;

            void visit(const ResultType& type) { std::visit(*this, type.shape); }
            void operator()(ScalarType scalar) { scalars.push_back(scalar); }

            void operator()(const SequenceType& sequence)
            {
                sequences.push_back(sequence.kind);
                visit(*sequence.element);
            }

            void operator()(const TupleType& tuple)
            {
                for (const auto& element : tuple.elements)
                    visit(element);
            }

            void operator()(const RecordType& record)
            {
                for (const auto& field : record.fields) {
                    names.push_back(field.name);
                    visit(field.type);
                }
            }
        };


        TEST(WeaveQL, VisitNestedRecordAndTupleCollectionsInOrder)
        {
            const ResultType key{TupleType{{{text}, {integer}}}};
            EXPECT_NE(key, (ResultType{TupleType{{{integer}, {text}}}}));
            const ResultType value{TupleType{{key, list_of({real, true}), {boolean}, {null}}}};
            const ResultType record{RecordType{{
                {Field::storage_id, {uuid}},
                {NamedField{"samples"}, list_of(value)},
                {Field::blob, {binary}}
            }}};
            const auto results = collection_of(record);
            TypeWalk walk;
            walk.visit(results);
            using enum SequenceType::Kind;
            EXPECT_EQ(walk.sequences, (std::vector<SequenceType::Kind>{collection, list, list}));
            EXPECT_EQ(walk.names, (std::vector<FieldRef>{Field::storage_id, NamedField{"samples"}, Field::blob}));
            EXPECT_EQ(walk.scalars, (std::vector<ScalarType>{uuid, text, integer, real, boolean, null, binary}));
            EXPECT_EQ(collection_of(value), collection_of(ResultType{value}));
        }

    } // namespace

} // namespace logweaver::impl::query
