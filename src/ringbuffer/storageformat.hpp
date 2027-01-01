// File: src/ringbuffer/storageformat.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "record.hpp"


namespace logweaver::impl::storage {

    // v8, from either edge towards the centre:
    // Config | Global | Metadata | [primary schedule only] | Descriptor[count] | rings (and optional slack).
    // Each block is little-endian, including the blocks at the far end.
    struct Config {
        static constexpr std::uint64_t magic = 0x085445535657474CULL;
        std::uint64_t signature{magic};
        std::uint64_t total{};
        std::uint64_t count{};
        std::uint64_t generation{};
        std::uint32_t table_crc{};
        SeverityMapping mapping{};
        std::uint32_t crc{};

        using Layout = HeaderLayout<
            Config, &Config::signature, &Config::total, &Config::count,
            &Config::generation, &Config::table_crc, &Config::mapping, &Config::crc
        >;

        bool operator==(const Config&) const = default;
    };

    struct Descriptor {
        offset_t offset{};
        std::uint64_t size{};
        std::uint32_t crc{};

        using Layout = HeaderLayout<
            Descriptor, &Descriptor::offset, &Descriptor::size, &Descriptor::crc
        >;

        bool operator==(const Descriptor&) const = default;
    };

    struct Global {
        static constexpr std::uint64_t magic = 0x08544E435657474CULL;
        std::uint64_t signature{magic};
        std::uint64_t generation{};
        counter_t counter{};
        std::uint32_t crc{};

        using Layout = HeaderLayout<
            Global, &Global::signature, &Global::generation, &Global::counter, &Global::crc
        >;
    };

    struct Metadata {
        static constexpr std::uint64_t magic = 0x0841544D5657474CULL;
        std::uint64_t signature{magic};
        std::uint64_t generation{};
        std::uint64_t uuid_high{}, uuid_low{};
        std::uint64_t boot_high{}, boot_low{};
        std::uint64_t time_base{};
        std::uint64_t timer_frequency{};
        std::uint64_t correction_ns{};
        std::uint64_t correction_monotonic_ns{};
        std::uint64_t config_generation{};
        std::uint32_t config_crc{};
        std::uint32_t crc{};

        using Layout = HeaderLayout<
            Metadata, &Metadata::signature, &Metadata::generation,
            &Metadata::uuid_high, &Metadata::uuid_low, &Metadata::boot_high, &Metadata::boot_low,
            &Metadata::time_base, &Metadata::timer_frequency, &Metadata::correction_ns,
            &Metadata::correction_monotonic_ns, &Metadata::config_generation,
            &Metadata::config_crc, &Metadata::crc
        >;

        bool operator==(const Metadata&) const = default;
    };

    struct ScheduleFrame : platform::OffsetSchedule {
        std::uint32_t crc{};
        using Layout = HeaderLayout<ScheduleFrame, &ScheduleFrame::edges, &ScheduleFrame::minutes,
                                    &ScheduleFrame::count, &ScheduleFrame::crc>;
    };

    inline constexpr auto schedule_size = ScheduleFrame::Layout::size;
    static_assert(schedule_size == 44);
    inline constexpr auto config_size = Config::Layout::size;
    static_assert(config_size == 40 + severity_count * sizeof(std::uint64_t));
    inline constexpr auto state_size = Global::Layout::size;
    inline constexpr auto metadata_size = Metadata::Layout::size;
    inline constexpr auto descriptor_size = Descriptor::Layout::size;
    inline constexpr auto fixed_size = config_size + state_size + metadata_size;

    // Callers first check that both sides fit, including all descriptors.
    constexpr std::size_t trailer_size(std::size_t count) noexcept
    {
        return fixed_size + count * descriptor_size;
    }

    constexpr std::size_t data_offset(std::size_t count) noexcept
    {
        return schedule_size + trailer_size(count);
    }

    constexpr std::size_t overhead(std::size_t count) noexcept
    {
        return data_offset(count) + trailer_size(count);
    }

    template<class Span>
    Span schedule_bytes(Span memory) noexcept
    {
        return memory.subspan(fixed_size, schedule_size);
    }

    template<class Span>
    Span block(Span memory, std::size_t copy, std::size_t offset, std::size_t size) noexcept
    {
        return memory.subspan(copy ? memory.size() - offset - size : offset, size);
    }

    template<class Span>
    Span config_bytes(Span memory, std::size_t copy) noexcept
    {
        return block(memory, copy, 0, config_size);
    }

    template<class Span>
    Span state_bytes(Span memory, std::size_t copy) noexcept
    {
        return block(memory, copy, config_size, state_size);
    }

    template<class Span>
    Span metadata_bytes(Span memory, std::size_t copy) noexcept
    {
        return block(memory, copy, config_size + state_size, metadata_size);
    }

    template<class Span>
    Span table(Span memory, std::size_t count, std::size_t copy) noexcept
    {
        return block(memory, copy, copy ? fixed_size : fixed_size + schedule_size, count * descriptor_size);
    }

} // namespace logweaver::impl::storage
