// File: src/query/source.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>


namespace logweaver::impl::query {

    struct SourceSpan {
        std::size_t begin{}, end{}; // Half-open byte range.
        std::size_t line{}, column{}; // One-based scalar coordinates, zero for programmatic IR.
        bool operator==(const SourceSpan&) const = default;
    };

} // namespace logweaver::impl::query
