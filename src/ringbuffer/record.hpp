#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

namespace logweaver::impl {

    using offset_t = std::uint64_t;
    using counter_t = std::uint64_t;
    using timestamp_t = std::uint64_t;
    using message_size_t = std::uint32_t;
    using blob_size_t = std::uint32_t;
    using string_size_t = std::uint16_t;

    using Blob = std::span<const std::byte>;
    using MutableBlob = std::span<std::byte>;


    struct LogEntry {
        std::string_view tag{};
        std::string_view message{};
        std::string_view format{};
        Blob blob{};
    };


    template<class Header, auto... Members>
    struct HeaderLayout {

    private:

        template<auto Left, auto Right>
        static constexpr bool same_member =
            std::is_same_v<
                std::integral_constant<decltype(Left), Left>,
                std::integral_constant<decltype(Right), Right>
            >;

    public:

        static constexpr std::size_t size =
            (sizeof(std::declval<Header&>().*Members) + ...);


        template<auto Member>
        [[nodiscard]]
        static consteval std::size_t offset()
        {
            static_assert(
                (same_member<Member, Members> || ...),
                "Member is missing from the serialized layout"
            );

            constexpr std::array sizes{
                sizeof(std::declval<Header&>().*Members)...
            };

            constexpr std::array matches{
                same_member<Member, Members>...
            };

            std::size_t result{};

            for (std::size_t i = 0; i < sizes.size(); ++i) {
                if (matches[i])
                    return result;

                result += sizes[i];
            }

            return result;
        }


        template<class H, class Visitor>
        static constexpr void visit(H& header, Visitor visitor) noexcept
        {
            (visitor(header.*Members), ...);
        }
    };


    struct RecordHeader {

        // "LGWVREC" + version 1
        static constexpr std::uint64_t signature_v1 =
            0x014345525657474CULL;

        std::uint64_t signature{};

        offset_t next{};
        offset_t next_inv{};

        std::uint32_t crc{};

        counter_t counter{};

        timestamp_t utc_time{};
        timestamp_t sort_time{};

        message_size_t message_size{};
        blob_size_t blob_size{};
        string_size_t tag_size{};
        string_size_t format_size{};


        // Little Endian.
        // CRC covers counter through the last payload byte.
        // Payload order: tag, message, format, blob.

        using Layout = HeaderLayout<
            RecordHeader,
            &RecordHeader::signature,
            &RecordHeader::next,
            &RecordHeader::next_inv,
            &RecordHeader::crc,
            &RecordHeader::counter,
            &RecordHeader::utc_time,
            &RecordHeader::sort_time,
            &RecordHeader::message_size,
            &RecordHeader::blob_size,
            &RecordHeader::tag_size,
            &RecordHeader::format_size
        >;

        static constexpr std::size_t serialized_size = Layout::size;
    };


    struct RecordView {
        RecordHeader header{};
        LogEntry entry{};
    };


    // Structural decoding only.
    // The entry borrows source memory.
    // The header is an independent snapshot.

    [[nodiscard]]
    std::optional<RecordView> read_record(Blob source) noexcept;


    // Input data must not overlap the written range.
    // Failure leaves destination unchanged.

    [[nodiscard]]
    bool write_record(
        MutableBlob destination,
        counter_t counter,
        offset_t next,
        const LogEntry& entry,
        timestamp_t utc_time = 0,
        timestamp_t sort_time = 0
    ) noexcept;


    // Updates both next and next_inv.
    // Does not validate or recalculate CRC.

    [[nodiscard]]
    bool update_next(
        MutableBlob destination,
        offset_t next
    ) noexcept;


    // The ring must additionally validate the target of next.

    [[nodiscard]]
    bool check_integrity(const RecordView& record) noexcept;


} // namespace logweaver::impl
