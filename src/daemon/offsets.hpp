// File: src/daemon/offsets.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "diagnostics.hpp"


namespace logweaver::impl::daemon {

    // Owned by the single application loop, independently of database retries.
    class OffsetMaintenance {
    public:
        using Clock = std::chrono::steady_clock;

        Clock::time_point due() const noexcept { return due_; }

        void poll(DiagnosticStorage storage)
        {
            const auto now = Clock::now();
            if (now >= due_) {
                refresh(storage, platform::unix_seconds(), platform::system_provider());
                due_ = now + std::chrono::minutes{1};
            }
        }

        void refresh(DiagnosticStorage storage, std::int64_t seconds, platform::OffsetProvider provider)
        {
            schedule_ = provider ? platform::prepare_offsets(seconds, provider, schedule_) :
                                   platform::OffsetSchedule{};
            // Also replace an interrupted optional block on an unchanged poll.
            storage.lock()->publish_offsets(schedule_);
        }

    private:
        Clock::time_point due_{Clock::time_point::min()};
        platform::OffsetSchedule schedule_{};
    };

} // namespace logweaver::impl::daemon
