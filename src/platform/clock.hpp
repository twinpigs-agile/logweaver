// File: src/platform/clock.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "../clockmetadata.hpp"


namespace logweaver::impl::platform {

    Uuid new_uuid();

    // Same clock and epoch used for storage time bases.
    std::uint64_t monotonic_ns();

    // time_base is Unix time in nanoseconds minus the boot-relative sample.
    // Clock corrections start at zero. Never infer boot identity from time.
    ClockMetadata sample_clock();

} // namespace logweaver::impl::platform
