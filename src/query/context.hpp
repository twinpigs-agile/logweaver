// File: src/query/context.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <optional>


namespace logweaver::impl::query {

    // Execution inputs shared by the main query and all nested queries.
    // UTC Unix nanoseconds in [from_ns, to_ns), with nullopt for no upper bound.
    struct QueryContext {
        std::int64_t from_ns;
        std::optional<std::int64_t> to_ns;
        std::int64_t now_ns;

        constexpr QueryContext(std::int64_t from, std::optional<std::int64_t> to, std::int64_t now) noexcept
            : from_ns(from), to_ns(to), now_ns(now)
        {}
    };

} // namespace logweaver::impl::query
