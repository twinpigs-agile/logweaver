// File: src/query/types.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>


namespace logweaver::impl::query {

    enum class Field {
        storage_id, counter, record_crc, ring, received_ns,
        time_base, monotonic_ns, time, hostname, process, pid, tid,
        severity, tag, message, format, blob
    };

    // Keep a field name distinct from both a string literal and a variable.
    struct NamedField {
        std::string name;
        bool operator==(const NamedField&) const = default;
    };

    using FieldRef = std::variant<Field, NamedField>;

    enum class ScalarType { null, boolean, integer, real, text, uuid, binary, timestamp, duration, severity };

    struct Timestamp {
        std::int64_t ns{};
        bool operator==(const Timestamp&) const = default;
    };

    struct Duration {
        std::int64_t ns{};
        bool operator==(const Duration&) const = default;
    };

    struct ResultType;
    struct RecordField;

    // A list is a value. A collection describes a stream of query results.
    struct SequenceType {
        enum class Kind { list, collection };
        Kind kind;
        std::shared_ptr<const ResultType> element;
        bool operator==(const SequenceType&) const;
    };

    struct TupleType {
        std::vector<ResultType> elements;
        bool operator==(const TupleType&) const = default;
    };

    struct RecordType {
        std::vector<RecordField> fields;
        bool operator==(const RecordType&) const = default;
    };

    // Nullability belongs to each level, including individual tuple or list elements.
    struct ResultType {
        std::variant<ScalarType, SequenceType, TupleType, RecordType> shape;
        bool nullable{};
        bool operator==(const ResultType&) const = default;
    };

    struct RecordField {
        FieldRef name;
        ResultType type;
        bool operator==(const RecordField&) const = default;
    };

    inline bool SequenceType::operator==(const SequenceType& other) const
    {
        return kind == other.kind && (element == other.element ||
            (element && other.element && *element == *other.element));
    }

    [[nodiscard]] inline ResultType list_of(ResultType element)
    {
        return {SequenceType{SequenceType::Kind::list, std::make_shared<const ResultType>(std::move(element))}};
    }

    [[nodiscard]] inline ResultType collection_of(ResultType element)
    {
        return {SequenceType{SequenceType::Kind::collection, std::make_shared<const ResultType>(std::move(element))}};
    }

    [[nodiscard]] inline const RecordType& event_schema()
    {
        using enum ScalarType;
        static const RecordType schema{{
            {Field::storage_id, {uuid}},
            {Field::counter, {integer}},
            {Field::record_crc, {integer}},
            {Field::ring, {integer}},
            {Field::received_ns, {timestamp}},
            {Field::time_base, {timestamp}},
            {Field::monotonic_ns, {duration}},
            {Field::time, {timestamp}},
            {Field::hostname, {text}},
            {Field::process, {text}},
            {Field::pid, {integer}},
            {Field::tid, {integer}},
            {Field::severity, {severity}},
            {Field::tag, {text}},
            {Field::message, {text}},
            {Field::format, {text}},
            {Field::blob, {binary}}
        }};
        return schema;
    }

} // namespace logweaver::impl::query
