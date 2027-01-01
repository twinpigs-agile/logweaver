// File: src/query/context.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "types.hpp"


namespace logweaver::impl::query {

    // One execution-wide sample. The program defines its own history scope.
    struct QueryContext {
        Timestamp now;
        int utc_offset_minutes{};
        explicit constexpr QueryContext(Timestamp now, int offset = 0) noexcept
            : now(now), utc_offset_minutes(offset) {}
    };

} // namespace logweaver::impl::query
