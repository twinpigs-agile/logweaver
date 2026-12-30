// File: src/daemon/diagnostics.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "../storage/storage.hpp"

#include <cstdio>


namespace logweaver::impl::daemon {

    inline void unavailable(std::string_view message) noexcept
    {
        std::fprintf(stderr, "logweaver: SYSTEM diagnostic unavailable: %.*s\n",
                     static_cast<int>(message.size()), message.data());
    }

    inline constexpr RecoveryDiagnostics recovery_diagnostics{
        unavailable,
        [](RingError error, const CollectionRepair& result) noexcept {
            std::fprintf(stderr, "logweaver: storage recovery failed reason=%d error=%d rings_checked=%llu\n",
                         int(error), int(result.error), static_cast<unsigned long long>(result.buffers));
        }
    };

    inline void report_or_fallback(RingBuffers& buffers, std::string_view message) noexcept
    {
        if (!Storage::report(buffers, message))
            unavailable(message);
    }

} // namespace logweaver::impl::daemon
