// File: src/query/context.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "types.hpp"


namespace logweaver::impl::query {

    // One execution-wide sample. The program defines its own history scope.
    struct QueryContext {
        Timestamp now;
        explicit constexpr QueryContext(Timestamp now) noexcept : now(now) {}
    };

} // namespace logweaver::impl::query
