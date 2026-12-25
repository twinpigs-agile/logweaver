#pragma once

#include "binary.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>


namespace logweaver::impl {

    using offset_t = std::uint64_t;
    using counter_t = std::uint64_t;
    using timestamp_t = std::uint64_t;

    using message_size_t = std::uint32_t;
    using blob_size_t = std::uint32_t;
    using string_size_t = std::uint16_t;


    inline constexpr offset_t invalid_offset =
        std::numeric_limits<offset_t>::max();


    struct LogEntry {

        timestamp_t utc_time{};
        timestamp_t sort_time{};

        std::uint64_t pid{};
        std::uint64_t tid{};

        std::string_view hostname{};
        std::string_view process{};

        std::string_view tag{};
        std::string_view message{};
        std::string_view format{};

        Blob blob{};


        [[nodiscard]]
        auto fields() const noexcept
        {
            return std::array{
                as_blob(hostname),
                as_blob(process),
                as_blob(tag),
                as_blob(message),
                as_blob(format),
                blob
            };
        }
    };


    struct RecordHeader {

        // "LGWVREC" + version 3
        static constexpr std::uint64_t signature_v3 =
            0x034345525657474CULL;

        std::uint64_t signature{};

        offset_t prev{};
        offset_t prev_inv{};

        offset_t next{};
        offset_t next_inv{};

        std::uint32_t crc{};

        counter_t counter{};

        timestamp_t utc_time{};
        timestamp_t sort_time{};

        std::uint64_t pid{};
        std::uint64_t tid{};

        message_size_t message_size{};
        blob_size_t blob_size{};
        string_size_t hostname_size{};
        string_size_t process_size{};
        string_size_t tag_size{};
        string_size_t format_size{};


        using Layout = HeaderLayout<
            RecordHeader,
            &RecordHeader::signature,
            &RecordHeader::prev,
            &RecordHeader::prev_inv,
            &RecordHeader::next,
            &RecordHeader::next_inv,
            &RecordHeader::crc,
            &RecordHeader::counter,
            &RecordHeader::utc_time,
            &RecordHeader::sort_time,
            &RecordHeader::pid,
            &RecordHeader::tid,
            &RecordHeader::message_size,
            &RecordHeader::blob_size,
            &RecordHeader::hostname_size,
            &RecordHeader::process_size,
            &RecordHeader::tag_size,
            &RecordHeader::format_size
        >;

        static constexpr std::size_t serialized_size =
            Layout::size;


        [[nodiscard]]
        bool valid_prev() const noexcept
        {
            return prev_inv == static_cast<offset_t>(~prev);
        }


        [[nodiscard]]
        bool valid_next() const noexcept
        {
            return next_inv == static_cast<offset_t>(~next);
        }


        [[nodiscard]]
        bool valid_links() const noexcept
        {
            return valid_prev() && valid_next();
        }
    };


    struct RecordView {

        RecordHeader header{};
        LogEntry entry{};


        [[nodiscard]]
        std::size_t size() const noexcept
        {
            return RecordHeader::serialized_size +
                   entry.hostname.size() +
                   entry.process.size() +
                   entry.tag.size() +
                   entry.message.size() +
                   entry.format.size() +
                   entry.blob.size();
        }
    };


    [[nodiscard]]
    std::optional<std::size_t> encoded_size(
        const LogEntry& entry
    ) noexcept;


    [[nodiscard]]
    bool has_signature(Blob source) noexcept;


    [[nodiscard]]
    bool invalidate_record(MutableBlob destination) noexcept;


    [[nodiscard]]
    std::optional<RecordView> read_record(Blob source) noexcept;


    [[nodiscard]]
    bool write_record(
        MutableBlob destination,
        counter_t counter,
        offset_t prev,
        offset_t next,
        const LogEntry& entry
    ) noexcept;


    [[nodiscard]]
    bool update_prev(
        MutableBlob destination,
        offset_t prev
    ) noexcept;


    [[nodiscard]]
    bool update_next(
        MutableBlob destination,
        offset_t next
    ) noexcept;


    [[nodiscard]]
    bool check_payload(const RecordView& record) noexcept;


    [[nodiscard]]
    bool check_integrity(const RecordView& record) noexcept;


} // namespace logweaver::impl
