// File: src/platform/clock.hpp
#pragma once

#include "../clockmetadata.hpp"


namespace logweaver::impl::platform {

    Uuid new_uuid();

    // time_base is Unix time in nanoseconds minus the boot-relative sample.
    // Clock corrections start at zero. Never infer boot identity from time.
    ClockMetadata sample_clock();

} // namespace logweaver::impl::platform
