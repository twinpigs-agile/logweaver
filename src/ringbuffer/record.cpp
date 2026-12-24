#include "record.hpp"

#include <array>
#include <bit>
#include <climits>
#include <concepts>
#include <cstring>
#include <functional>
#include <limits>

namespace logweaver::impl {

    namespace {

        using Header = RecordHeader;

        constexpr auto header_size = Header::serialized_size;

        constexpr auto link_offset = sizeof(Header::signature);

        constexpr auto crc_offset =
            link_offset + 2 * sizeof(offset_t);

        constexpr auto covered_offset =
            crc_offset + sizeof(Header::crc);

        static_assert(header_size * CHAR_BIT == 512);
        static_assert(covered_offset * CHAR_BIT == 224);


        // The caller checks the entire fixed-size range
        // before advancing the cursor.

        template<std::unsigned_integral T>
        void write_integer(MutableBlob& out, T value) noexcept
        {
            if constexpr (std::endian::native == std::endian::little) {
                std::memcpy(out.data(), &value, sizeof(T));
            } else {
                for (std::size_t i = 0; i < sizeof(T); ++i)
                    out[i] = static_cast<std::byte>(
                        value >> (CHAR_BIT * i)
                    );
            }

            out = out.subspan(sizeof(T));
        }


        template<std::unsigned_integral T>
        void read_integer(Blob& in, T& value) noexcept
        {
            if constexpr (std::endian::native == std::endian::little) {
                std::memcpy(&value, in.data(), sizeof(T));
            } else {
                std::uint64_t result{};

                for (std::size_t i = 0; i < sizeof(T); ++i)
                    result |= std::to_integer<std::uint64_t>(in[i])
                              << (CHAR_BIT * i);

                value = static_cast<T>(result);
            }

            in = in.subspan(sizeof(T));
        }


        void write_header(
            MutableBlob out,
            const Header& header
        ) noexcept
        {
            Header::Layout::visit(header, [&](auto value) {
                write_integer(out, value);
            });
        }


        // CRC-32/ISO-HDLC

        constexpr auto crc_table = [] {
            std::array<std::uint32_t, 256> table{};

            for (std::uint32_t i = 0; i < table.size(); ++i) {
                auto value = i;

                for (int bit = 0; bit < 8; ++bit)
                    value = (value >> 1) ^
                            ((value & 1u) ? 0xEDB88320u : 0u);

                table[i] = value;
            }

            return table;
        }();


        class Crc32 {

            std::uint32_t state_ = 0xFFFFFFFFu;

        public:

            void append(Blob data) noexcept
            {
                for (auto byte : data) {
                    auto word = std::to_integer<std::uint32_t>(byte);

                    for (int shift = 0; shift < CHAR_BIT; shift += 8)
                        state_ = (state_ >> 8) ^
                            crc_table[(state_ ^ (word >> shift)) & 0xFFu];
                }
            }


            [[nodiscard]]
            std::uint32_t value() const noexcept
            {
                return state_ ^ 0xFFFFFFFFu;
            }
        };


        [[nodiscard]]
        auto fields(const LogEntry& entry) noexcept
        {
            return std::array<Blob, 4>{
                std::as_bytes(std::span{entry.tag}),
                std::as_bytes(std::span{entry.message}),
                std::as_bytes(std::span{entry.format}),
                entry.blob
            };
        }


        [[nodiscard]]
        bool overlaps(Blob a, Blob b) noexcept
        {
            if (a.empty() || b.empty())
                return false;

            const std::less<const std::byte*> before;

            return before(a.data(), b.data() + b.size()) &&
                   before(b.data(), a.data() + a.size());
        }


        [[nodiscard]]
        bool take_string(
            Blob& in,
            std::uint32_t length,
            std::string_view& result
        ) noexcept
        {
            if (length > in.size())
                return false;

            const auto size = static_cast<std::size_t>(length);

            result = size == 0
                ? std::string_view{}
                : std::string_view{
                    reinterpret_cast<const char*>(in.data()),
                    size
                };

            in = in.subspan(size);

            return true;
        }

    } // namespace


    std::optional<RecordView> read_record(Blob source) noexcept
    {
        if (source.size() < header_size)
            return std::nullopt;

        RecordView record;

        auto& h = record.header;
        auto& entry = record.entry;

        Header::Layout::visit(h, [&](auto& value) {
            read_integer(source, value);
        });

        if (h.signature != Header::signature_v1 ||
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
        offset_t next,
        const LogEntry& entry,
        timestamp_t utc_time,
        timestamp_t sort_time
    ) noexcept
    {
        if (destination.size() < header_size ||
            entry.tag.size() > std::numeric_limits<string_size_t>::max() ||
            entry.message.size() > std::numeric_limits<message_size_t>::max() ||
            entry.format.size() > std::numeric_limits<string_size_t>::max() ||
            entry.blob.size() > std::numeric_limits<blob_size_t>::max())
            return false;

        const auto payload = fields(entry);

        auto remaining = destination.size() - header_size;

        for (auto field : payload) {
            if (field.size() > remaining)
                return false;

            remaining -= field.size();
        }

        auto record = destination.first(
            destination.size() - remaining
        );

        for (auto field : payload)
            if (overlaps(record, field))
                return false;

        const Header header{
            .signature = Header::signature_v1,
            .next = next,
            .next_inv = static_cast<offset_t>(~next),
            .crc = 0,
            .counter = counter,
            .utc_time = utc_time,
            .sort_time = sort_time,
            .message_size = static_cast<message_size_t>(entry.message.size()),
            .blob_size = static_cast<blob_size_t>(entry.blob.size()),
            .tag_size = static_cast<string_size_t>(entry.tag.size()),
            .format_size = static_cast<string_size_t>(entry.format.size())
        };

        write_header(record, header);

        auto out = record.subspan(header_size);

        for (auto field : payload) {
            if (!field.empty())
                std::memcpy(out.data(), field.data(), field.size());

            out = out.subspan(field.size());
        }

        Crc32 crc;

        crc.append(record.subspan(covered_offset));

        auto checksum = record.subspan(crc_offset);

        write_integer(checksum, crc.value());

        return true;
    }


    bool update_next(
        MutableBlob destination,
        offset_t next
    ) noexcept
    {
        if (!read_record(destination))
            return false;

        auto links = destination.subspan(link_offset);

        write_integer(links, next);
        write_integer(links, static_cast<offset_t>(~next));

        return true;
    }


    bool check_integrity(const RecordView& record) noexcept
    {
        const auto& h = record.header;
        const auto& entry = record.entry;

        if (h.signature != Header::signature_v1 ||
            h.next_inv != static_cast<offset_t>(~h.next) ||
            h.tag_size != entry.tag.size() ||
            h.message_size != entry.message.size() ||
            h.format_size != entry.format.size() ||
            h.blob_size != entry.blob.size())
            return false;

        // Reconstruct the serialized header from the decoded snapshot.

        std::array<std::byte, header_size> bytes;

        write_header(bytes, h);

        Crc32 crc;

        crc.append(Blob{bytes}.subspan(covered_offset));

        for (auto field : fields(entry))
            crc.append(field);

        return h.crc == crc.value();
    }


} // namespace logweaver::impl
