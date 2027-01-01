// File: src/query/types.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>


namespace logweaver::impl::query {

    enum class Field {
        storage_id, counter, record_crc, ring, received_ns,
        time_base, monotonic_ns, time, hostname, process, pid, tid,
        severity, tag, message, format, blob, utc_offset, local_time
    };

    // Keep a field name distinct from both a string literal and a variable.
    struct NamedField {
        std::string name;
        bool operator==(const NamedField&) const = default;
    };

    using FieldRef = std::variant<Field, NamedField>;

    enum class ScalarType { null, boolean, integer, real, text, uuid, binary, timestamp, duration, severity, date, time_of_day };

    struct Timestamp {
        std::int64_t ns{};
        bool operator==(const Timestamp&) const = default;
    };

    struct Duration {
        std::int64_t ns{};
        bool operator==(const Duration&) const = default;
    };

    struct Date {
        int year;
        unsigned month;
        unsigned day;
        bool operator==(const Date&) const = default;
    };

    struct TimeOfDay {
        std::int64_t ns;
        bool operator==(const TimeOfDay&) const = default;

        static constexpr TimeOfDay hms(unsigned h, unsigned m, unsigned s = 0, unsigned fraction_ns = 0)
        {
            if (h >= 24 || m >= 60 || s >= 60 || fraction_ns >= 1'000'000'000)
                return {-1}; // Rejected during literal validation.
            return {((h * 60 + m) * 60 + s) * 1'000'000'000LL + fraction_ns};
        }
    };

    constexpr bool valid_utc_offset(std::int64_t minutes)
    {
        return minutes >= -1439 && minutes <= 1439;
    }

    struct LocalDateTime {
        Date date;
        TimeOfDay time;
        std::optional<int> offset_minutes{}; // Absent means the execution offset.
        bool operator==(const LocalDateTime&) const = default;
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
            {Field::blob, {binary}},
            {Field::utc_offset, {integer, true}},
            {Field::local_time, {timestamp, true}}
        }};
        return schema;
    }

} // namespace logweaver::impl::query
