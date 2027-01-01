// File: src/ringbuffer/binary.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <bit>
#include <climits>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>


static_assert(CHAR_BIT == 8, "LogWeaver requires eight-bit bytes");
#if !defined(UINT8_MAX) || !defined(UINT16_MAX) || !defined(UINT32_MAX) || !defined(UINT64_MAX) || \
    !defined(INT16_MAX) || !defined(INT32_MAX) || !defined(INT64_MAX)
#error "LogWeaver requires uint8_t, uint16_t, uint32_t, uint64_t, int16_t, int32_t and int64_t"
#endif

namespace logweaver::impl {

    // Independent byte windows used for pointer subtraction must each
    // belong to one live array and have at most PTRDIFF_MAX bytes.
    using Blob = std::span<const std::byte>;
    using MutableBlob = std::span<std::byte>;


    template<typename T>
    concept strict_uint =
        std::unsigned_integral<T> &&
        !std::same_as<std::remove_cv_t<T>, bool>;


    template<typename T>
    concept wire_integer = strict_uint<T> || std::same_as<T, std::int16_t>;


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
        static constexpr void visit(H& header, Visitor visitor)
            noexcept((noexcept(visitor(header.*Members)) && ...))
        {
            (visitor(header.*Members), ...);
        }
    };


    // ------------------------------------------------------------
    // Physical memory write
    // ------------------------------------------------------------

#ifdef LOGWEAVER_FAULT_INJECTION

    // Provided by the fault injection test executable.

    void store_bytes(
        std::byte* destination,
        const void* source,
        std::size_t size
    ) noexcept;

    namespace fault {
        void observe_crc(Blob bytes) noexcept;
        void observe_touch(std::byte value) noexcept;
    }

#else

    inline void store_bytes(
        std::byte* destination,
        const void* source,
        std::size_t size
    ) noexcept
    {
        std::memcpy(destination, source, size);
    }

#endif


    // ------------------------------------------------------------
    // Integer serialization
    // ------------------------------------------------------------

    template<wire_integer T>
    inline void write_integer(MutableBlob& out, T value) noexcept
    {
        if constexpr (std::endian::native == std::endian::little) {
            store_bytes(out.data(), &value, sizeof(T));
        } else {
            std::array<std::byte, sizeof(T)> bytes{};

            for (std::size_t i = 0; i < sizeof(T); ++i)
                bytes[i] = static_cast<std::byte>(
                    static_cast<std::make_unsigned_t<T>>(value) >> (CHAR_BIT * i)
                );

            store_bytes(out.data(), bytes.data(), bytes.size());
        }

        out = out.subspan(sizeof(T));
    }


    template<wire_integer T>
    inline void read_integer(Blob& in, T& value) noexcept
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


    // ------------------------------------------------------------
    // Header serialization
    // ------------------------------------------------------------

    template<class Header>
    inline void write_header(
        MutableBlob destination,
        const Header& header
    ) noexcept
    {
        Header::Layout::visit(header, [&](const auto& value) noexcept {
            if constexpr (wire_integer<std::remove_cvref_t<decltype(value)>>)
                write_integer(destination, value);
            else
                for (auto element : value)
                    write_integer(destination, element);
        });
    }


    template<class Header>
    inline void read_header(
        Blob source,
        Header& header
    ) noexcept
    {
        Header::Layout::visit(header, [&](auto& value) noexcept {
            if constexpr (wire_integer<std::remove_cvref_t<decltype(value)>>)
                read_integer(source, value);
            else
                for (auto& element : value)
                    read_integer(source, element);
        });
    }


    template<wire_integer T>
    [[nodiscard]]
    inline T read_at(Blob source, std::size_t offset) noexcept
    {
        auto in = source.subspan(offset);

        T value{};

        read_integer(in, value);

        return value;
    }


    template<wire_integer T>
    inline void write_at(
        MutableBlob destination,
        std::size_t offset,
        T value
    ) noexcept
    {
        auto out = destination.subspan(offset);

        write_integer(out, value);
    }


    // ------------------------------------------------------------
    // Memory views
    // ------------------------------------------------------------

    [[nodiscard]]
    inline Blob as_blob(std::string_view value) noexcept
    {
        return std::as_bytes(std::span{value});
    }


    // Bring each page into use before entering a critical section. This
    // neither validates pointers nor keeps the pages resident.
    inline void touch_memory(Blob bytes, std::size_t page_size) noexcept
    {
        if (bytes.empty() || !page_size)
            return;

        const volatile std::byte* data = bytes.data();
        const auto last = bytes.size() - 1;
        std::size_t offset{};
        for (;;) {
            [[maybe_unused]] const auto value = data[offset];
#ifdef LOGWEAVER_FAULT_INJECTION
            fault::observe_touch(value);
#endif
            if (offset == last)
                break;
            // An unaligned range can end on a page beyond the last stride.
            offset = page_size < last - offset ? offset + page_size : last;
        }
    }


    [[nodiscard]]
    inline bool overlaps(Blob a, Blob b) noexcept
    {
        if (a.empty() || b.empty())
            return false;

        const std::less<const std::byte*> before;

        return before(a.data(), b.data() + b.size()) &&
               before(b.data(), a.data() + a.size());
    }


    // ------------------------------------------------------------
    // CRC-32/ISO-HDLC
    // ------------------------------------------------------------

    inline constexpr auto crc32_table = [] {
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
#ifdef LOGWEAVER_FAULT_INJECTION
            fault::observe_crc(data);
#endif
            for (auto byte : data) {
                const auto word =
                    std::to_integer<std::uint32_t>(byte);

                for (int shift = 0; shift < CHAR_BIT; shift += 8)
                    state_ = (state_ >> 8) ^
                        crc32_table[
                            (state_ ^ (word >> shift)) & 0xFFu
                        ];
            }
        }


        [[nodiscard]]
        std::uint32_t value() const noexcept
        {
            return state_ ^ 0xFFFFFFFFu;
        }
    };


    [[nodiscard]]
    inline std::uint32_t crc32(Blob data) noexcept
    {
        Crc32 crc;

        crc.append(data);

        return crc.value();
    }


} // namespace logweaver::impl
