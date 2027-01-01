// File: src/ringbuffer/record.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "../severity.hpp"
#include "../platform/offset.hpp"
#include "binary.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <type_traits>


namespace logweaver::impl {

    using offset_t = std::uint64_t;
    using counter_t = std::uint64_t;
    using timestamp_t = std::uint64_t;

    using message_size_t = std::uint32_t;
    using blob_size_t = std::uint32_t;
    using string_size_t = std::uint16_t;


    inline constexpr offset_t invalid_offset =
        std::numeric_limits<offset_t>::max();


    // All fields are borrowed for the call. Keep input ranges readable,
    // unchanged and independent of bytes the operation may overwrite.
    struct LogEntry {

        Severity severity{Severity::info};

        // Both timestamps are opaque metadata. Only the counter orders records.
        timestamp_t time_base{};
        timestamp_t monotonic_ns{};

        std::uint64_t pid{};
        std::uint64_t tid{};

        std::string_view hostname{};
        std::string_view process{};

        std::string_view tag{};
        std::string_view message{};
        std::string_view format{};

        Blob blob{};
        std::int16_t utc_offset_minutes{platform::unknown_offset};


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

        // "LGWVREC" + version 8
        static constexpr std::uint64_t signature_v8 =
            0x084345525657474CULL;

        std::uint64_t signature{};

        // Start-to-start byte distances, backward and forward respectively.
        // Include gaps and wrap padding. Both are zero only for a singleton.
        offset_t prev{};
        offset_t prev_inv{};

        offset_t next{};
        offset_t next_inv{};

        std::uint32_t crc{};

        counter_t counter{};

        timestamp_t time_base{};
        timestamp_t monotonic_ns{};

        std::uint64_t pid{};
        std::uint64_t tid{};

        message_size_t message_size{};
        blob_size_t blob_size{};
        string_size_t hostname_size{};
        string_size_t process_size{};
        string_size_t tag_size{};
        string_size_t format_size{};
        std::uint8_t severity{static_cast<std::uint8_t>(Severity::info)};
        std::int16_t utc_offset_minutes{platform::unknown_offset};


        using Layout = HeaderLayout<
            RecordHeader,
            &RecordHeader::signature,
            &RecordHeader::prev,
            &RecordHeader::prev_inv,
            &RecordHeader::next,
            &RecordHeader::next_inv,
            &RecordHeader::crc,
            &RecordHeader::counter,
            &RecordHeader::time_base,
            &RecordHeader::monotonic_ns,
            &RecordHeader::pid,
            &RecordHeader::tid,
            &RecordHeader::message_size,
            &RecordHeader::blob_size,
            &RecordHeader::hostname_size,
            &RecordHeader::process_size,
            &RecordHeader::tag_size,
            &RecordHeader::format_size,
            &RecordHeader::severity,
            &RecordHeader::utc_offset_minutes
        >;

        static constexpr std::size_t serialized_size =
            Layout::size;
    };


    // read_record() checks the signature, severity and lengths, then binds exactly
    // one record. The caller owns the bytes and must keep them stable for the
    // lifetime of the Record and every returned string_view or span. A write,
    // repair, reinitialization or relocation of its ring invalidates them.
    class Record {

        template<auto Member>
        [[nodiscard]]
        auto field() const noexcept
        {
            using T = std::remove_cvref_t<decltype(RecordHeader{}.*Member)>;
            return read_at<T>(bytes_, RecordHeader::Layout::offset<Member>());
        }

    public:

        [[nodiscard]] std::uint64_t signature() const noexcept { return field<&RecordHeader::signature>(); }
        [[nodiscard]] counter_t counter() const noexcept { return field<&RecordHeader::counter>(); }
        [[nodiscard]] Severity severity() const noexcept { return static_cast<Severity>(field<&RecordHeader::severity>()); }
        [[nodiscard]] std::int16_t utc_offset_minutes() const noexcept { return field<&RecordHeader::utc_offset_minutes>(); }
        [[nodiscard]] timestamp_t time_base() const noexcept { return field<&RecordHeader::time_base>(); }
        [[nodiscard]] timestamp_t monotonic_ns() const noexcept { return field<&RecordHeader::monotonic_ns>(); }
        [[nodiscard]] std::uint64_t pid() const noexcept { return field<&RecordHeader::pid>(); }
        [[nodiscard]] std::uint64_t tid() const noexcept { return field<&RecordHeader::tid>(); }

        [[nodiscard]] string_size_t hostname_size() const noexcept { return field<&RecordHeader::hostname_size>(); }
        [[nodiscard]] string_size_t process_size() const noexcept { return field<&RecordHeader::process_size>(); }
        [[nodiscard]] string_size_t tag_size() const noexcept { return field<&RecordHeader::tag_size>(); }
        [[nodiscard]] message_size_t message_size() const noexcept { return field<&RecordHeader::message_size>(); }
        [[nodiscard]] string_size_t format_size() const noexcept { return field<&RecordHeader::format_size>(); }
        [[nodiscard]] blob_size_t blob_size() const noexcept { return field<&RecordHeader::blob_size>(); }

        [[nodiscard]] std::string_view hostname() const noexcept;
        [[nodiscard]] std::string_view process() const noexcept;
        [[nodiscard]] std::string_view tag() const noexcept;
        [[nodiscard]] std::string_view message() const noexcept;
        [[nodiscard]] std::string_view format() const noexcept;
        [[nodiscard]] Blob blob() const noexcept;

        [[nodiscard]] offset_t prev() const noexcept { return field<&RecordHeader::prev>(); }
        [[nodiscard]] offset_t next() const noexcept { return field<&RecordHeader::next>(); }
        [[nodiscard]] offset_t prev_inv() const noexcept { return field<&RecordHeader::prev_inv>(); }
        [[nodiscard]] offset_t next_inv() const noexcept { return field<&RecordHeader::next_inv>(); }
        [[nodiscard]] std::uint32_t crc() const noexcept { return field<&RecordHeader::crc>(); }
        [[nodiscard]] std::size_t size() const noexcept { return bytes_.size(); }
        [[nodiscard]] Blob raw() const noexcept { return bytes_; }

        [[nodiscard]]
        bool valid_prev() const noexcept { return prev_inv() == ~prev(); }

        [[nodiscard]]
        bool valid_next() const noexcept { return next_inv() == ~next(); }

        [[nodiscard]]
        bool valid_links() const noexcept { return valid_prev() && valid_next(); }

    private:

        friend std::optional<Record> read_record(Blob source) noexcept;
        friend class RingReader;

        explicit Record(Blob bytes) noexcept : bytes_(bytes) {}

        [[nodiscard]]
        std::string_view text(std::size_t offset, std::size_t length) const noexcept;

        Blob bytes_;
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
    std::optional<Record> read_record(Blob source) noexcept;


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


    // CRC covers the serialized counter, metadata, lengths and payload.
    // Recovery can still use a record whose mutable links were damaged.
    [[nodiscard]]
    bool check_payload(const Record& record) noexcept;


    // Additionally check the complemented links. Only the enclosing ring
    // can verify the targets and their reciprocal links.
    [[nodiscard]]
    bool check_integrity(const Record& record) noexcept;


} // namespace logweaver::impl
