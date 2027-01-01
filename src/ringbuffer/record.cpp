// File: src/ringbuffer/record.cpp
// SPDX-License-Identifier: Apache-2.0
#include "record.hpp"

#include <climits>
#include <limits>


namespace logweaver::impl {

    namespace {

        using Header = RecordHeader;
        using Layout = Header::Layout;

        constexpr auto header_size = Layout::size;

        constexpr auto signature_offset =
            Layout::offset<&Header::signature>();

        constexpr auto prev_offset =
            Layout::offset<&Header::prev>();

        constexpr auto prev_inv_offset =
            Layout::offset<&Header::prev_inv>();

        constexpr auto next_offset =
            Layout::offset<&Header::next>();

        constexpr auto next_inv_offset =
            Layout::offset<&Header::next_inv>();

        constexpr auto crc_offset =
            Layout::offset<&Header::crc>();

        constexpr auto covered_offset =
            Layout::offset<&Header::counter>();

        static_assert(header_size * CHAR_BIT == 824);

        static_assert(signature_offset == 0);

        static_assert(prev_offset < covered_offset);
        static_assert(prev_inv_offset < covered_offset);
        static_assert(next_offset < covered_offset);
        static_assert(next_inv_offset < covered_offset);
        static_assert(crc_offset < covered_offset);
        static_assert(Layout::offset<&Header::severity>() >= covered_offset);

        constexpr bool valid_source_offset(std::int16_t minutes) noexcept
        {
            return minutes == platform::unknown_offset || platform::valid_offset(minutes);
        }

    } // namespace


    std::optional<std::size_t> encoded_size(
        const LogEntry& entry
    ) noexcept
    {
        if (!valid_severity(entry.severity) || !valid_source_offset(entry.utc_offset_minutes) ||
            entry.hostname.size() >
                std::numeric_limits<string_size_t>::max() ||
            entry.process.size() >
                std::numeric_limits<string_size_t>::max() ||
            entry.tag.size() >
                std::numeric_limits<string_size_t>::max() ||
            entry.message.size() >
                std::numeric_limits<message_size_t>::max() ||
            entry.format.size() >
                std::numeric_limits<string_size_t>::max() ||
            entry.blob.size() >
                std::numeric_limits<blob_size_t>::max())
            return std::nullopt;

        std::size_t result = header_size;

        for (auto field : entry.fields()) {
            if (field.size() >
                std::numeric_limits<std::size_t>::max() - result)
                return std::nullopt;

            result += field.size();
        }

        return result;
    }


    bool has_signature(Blob source) noexcept
    {
        if (source.size() < sizeof(Header::signature))
            return false;

        return read_at<std::uint64_t>(
            source,
            signature_offset
        ) == Header::signature_v8;
    }


    bool invalidate_record(MutableBlob destination) noexcept
    {
        if (destination.size() < sizeof(Header::signature))
            return false;

        write_at(
            destination,
            signature_offset,
            std::uint64_t{}
        );

        return true;
    }


    std::optional<Record> read_record(Blob source) noexcept
    {
        if (source.size() < header_size || !has_signature(source))
            return std::nullopt;

        // The length fields (two u32 and four u16) fit in a u64 sum,
        // including on platforms where size_t is narrower.
        const Record record{source};
        if (!valid_severity(record.severity()) || !valid_source_offset(record.utc_offset_minutes()))
            return std::nullopt;

        const std::uint64_t length = std::uint64_t{header_size} +
            record.hostname_size() + record.process_size() + record.tag_size() +
            record.message_size() + record.format_size() + record.blob_size();

        if (length > source.size())
            return std::nullopt;

        return Record{source.first(static_cast<std::size_t>(length))};
    }


    std::string_view Record::text(std::size_t offset, std::size_t length) const noexcept
    {
        if (!length || offset > size() || length > size() - offset)
            return {};

        return {reinterpret_cast<const char*>(bytes_.data() + offset), length};
    }


    std::string_view Record::hostname() const noexcept
    {
        return text(header_size, hostname_size());
    }


    std::string_view Record::process() const noexcept
    {
        return text(header_size + hostname_size(), process_size());
    }


    std::string_view Record::tag() const noexcept
    {
        const auto offset = header_size + hostname_size() + process_size();
        return text(offset, tag_size());
    }


    std::string_view Record::message() const noexcept
    {
        const auto offset = header_size + hostname_size() + process_size() + tag_size();
        return text(offset, message_size());
    }


    std::string_view Record::format() const noexcept
    {
        const auto length = format_size();
        const auto tail = std::uint64_t{length} + blob_size();
        return tail <= size() ? text(size() - tail, length) : std::string_view{};
    }


    Blob Record::blob() const noexcept
    {
        const auto length = blob_size();
        return length <= size() ? bytes_.last(length) : Blob{};
    }


    bool write_record(
        MutableBlob destination,
        counter_t counter,
        offset_t prev,
        offset_t next,
        const LogEntry& entry
    ) noexcept
    {
        const auto size = encoded_size(entry);

        if (!size || *size > destination.size())
            return false;

        auto record = destination.first(*size);

        const auto fields = entry.fields();

        for (auto field : fields)
            if (overlaps(record, field))
                return false;

        const Header header{
            .signature = 0,
            .prev = prev,
            .prev_inv = static_cast<offset_t>(~prev),
            .next = next,
            .next_inv = static_cast<offset_t>(~next),
            .crc = 0,
            .counter = counter,
            .time_base = entry.time_base,
            .monotonic_ns = entry.monotonic_ns,
            .pid = entry.pid,
            .tid = entry.tid,
            .message_size =
                static_cast<message_size_t>(entry.message.size()),
            .blob_size =
                static_cast<blob_size_t>(entry.blob.size()),
            .hostname_size =
                static_cast<string_size_t>(entry.hostname.size()),
            .process_size =
                static_cast<string_size_t>(entry.process.size()),
            .tag_size =
                static_cast<string_size_t>(entry.tag.size()),
            .format_size =
                static_cast<string_size_t>(entry.format.size()),
            .severity = static_cast<std::uint8_t>(entry.severity),
            .utc_offset_minutes = entry.utc_offset_minutes
        };

        write_header(record, header);

        auto out = record.subspan(header_size);

        for (auto field : fields) {
            if (!field.empty())
                store_bytes(
                    out.data(),
                    field.data(),
                    field.size()
                );

            out = out.subspan(field.size());
        }

        write_at(
            record,
            crc_offset,
            crc32(record.subspan(covered_offset))
        );

        write_at(
            record,
            signature_offset,
            Header::signature_v8
        );

        return true;
    }


    bool update_prev(
        MutableBlob destination,
        offset_t prev
    ) noexcept
    {
        if (!read_record(destination))
            return false;

        write_at(destination, prev_offset, prev);

        write_at(
            destination,
            prev_inv_offset,
            static_cast<offset_t>(~prev)
        );

        return true;
    }


    bool update_next(
        MutableBlob destination,
        offset_t next
    ) noexcept
    {
        if (!read_record(destination))
            return false;

        write_at(destination, next_offset, next);

        write_at(
            destination,
            next_inv_offset,
            static_cast<offset_t>(~next)
        );

        return true;
    }


    bool check_payload(const Record& record) noexcept
    {
        return record.signature() == Header::signature_v8 &&
               valid_severity(record.severity()) && valid_source_offset(record.utc_offset_minutes()) &&
               record.crc() == crc32(record.raw().subspan(covered_offset));
    }


    bool check_integrity(const Record& record) noexcept
    {
        return record.valid_links() && check_payload(record);
    }


} // namespace logweaver::impl
