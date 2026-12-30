// File: src/platform/storageextent.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#ifndef _WIN32
#include <sys/types.h>
#endif


namespace logweaver::impl {

    // The complete window must fit before any conversion to a native size.
    // Windows uses a signed 64-bit file length. POSIX off_t may be narrower.
    inline constexpr std::size_t maximum_storage_size = std::min<std::uintmax_t>({
        std::numeric_limits<std::uint64_t>::max(),
        std::numeric_limits<std::size_t>::max(),
        std::numeric_limits<std::ptrdiff_t>::max(),
        std::numeric_limits<std::int64_t>::max(),
#ifndef _WIN32
        std::numeric_limits<off_t>::max(),
#endif
    });

} // namespace logweaver::impl
