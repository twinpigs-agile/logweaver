#include "record.hpp"

#include <array>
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

        static_assert(header_size * CHAR_BIT == 800);

        static_assert(signature_offset == 0);

        static_assert(prev_offset < covered_offset);
        static_assert(prev_inv_offset < covered_offset);
        static_assert(next_offset < covered_offset);
        static_assert(next_inv_offset < covered_offset);
        static_assert(crc_offset < covered_offset);


        [[nodiscard]]
        bool take_string(
            Blob& source,
            std::uint32_t length,
            std::string_view& result
        ) noexcept
        {
            if (length > source.size())
                return false;

            const auto size = static_cast<std::size_t>(length);

            result = size == 0
                ? std::string_view{}
                : std::string_view{
                    reinterpret_cast<const char*>(source.data()),
                    size
                };

            source = source.subspan(size);

            return true;
        }

    } // namespace


    std::optional<std::size_t> encoded_size(
        const LogEntry& entry
    ) noexcept
    {
        if (entry.hostname.size() >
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
        ) == Header::signature_v3;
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


    std::optional<RecordView> read_record(Blob source) noexcept
    {
        if (source.size() < header_size ||
            !has_signature(source))
            return std::nullopt;

        RecordView record;

        auto& h = record.header;
        auto& entry = record.entry;

        read_header(source, h);

        source = source.subspan(header_size);

        entry.utc_time = h.utc_time;
        entry.sort_time = h.sort_time;
        entry.pid = h.pid;
        entry.tid = h.tid;

        if (!take_string(source, h.hostname_size, entry.hostname) ||
            !take_string(source, h.process_size, entry.process) ||
            !take_string(source, h.tag_size, entry.tag) ||
            !take_string(source, h.message_size, entry.message) ||
            !take_string(source, h.format_size, entry.format) ||
            h.blob_size > source.size())
            return std::nullopt;

        entry.blob = source.first(
            static_cast<std::size_t>(h.blob_size)
        );

        return record;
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
            .utc_time = entry.utc_time,
            .sort_time = entry.sort_time,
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
                static_cast<string_size_t>(entry.format.size())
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
            Header::signature_v3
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


    bool check_payload(const RecordView& record) noexcept
    {
        const auto& h = record.header;
        const auto& entry = record.entry;

        if (h.signature != Header::signature_v3 ||
            h.utc_time != entry.utc_time ||
            h.sort_time != entry.sort_time ||
            h.pid != entry.pid ||
            h.tid != entry.tid ||
            h.hostname_size != entry.hostname.size() ||
            h.process_size != entry.process.size() ||
            h.tag_size != entry.tag.size() ||
            h.message_size != entry.message.size() ||
            h.format_size != entry.format.size() ||
            h.blob_size != entry.blob.size())
            return false;

        std::array<std::byte, header_size> bytes;

        write_header(bytes, h);

        Crc32 crc;

        crc.append(Blob{bytes}.subspan(covered_offset));

        for (auto field : entry.fields())
            crc.append(field);

        return h.crc == crc.value();
    }


    bool check_integrity(const RecordView& record) noexcept
    {
        return record.header.valid_links() &&
               check_payload(record);
    }


} // namespace logweaver::impl
