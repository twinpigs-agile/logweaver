// File: src/clockmetadata.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>


namespace logweaver::impl {

    struct Uuid {
        std::uint64_t high{};
        std::uint64_t low{};
        bool operator==(const Uuid&) const = default;
    };

    // The caller supplies all clock values. The signed correction (in ns)
    // is anchored at correction_monotonic_ns within this boot. The storage
    // layer neither samples clocks nor applies corrections to records.
    struct ClockMetadata {
        Uuid boot_id{};
        std::uint64_t time_base{};
        std::uint64_t timer_frequency{}; // ticks per second
        std::int64_t correction_ns{};
        std::uint64_t correction_monotonic_ns{};
        bool operator==(const ClockMetadata&) const = default;
    };

} // namespace logweaver::impl
