// File: src/platform/offset.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <limits>


namespace logweaver::impl::platform {

    inline constexpr auto unknown_offset = std::numeric_limits<std::int16_t>::min();
    inline constexpr std::uint64_t second_ns = 1'000'000'000;

    constexpr bool valid_offset(std::int64_t minutes) noexcept
    {
        return minutes >= -1439 && minutes <= 1439;
    }

    constexpr std::int16_t offset_from_seconds(std::int64_t seconds) noexcept
    {
        return seconds % 60 == 0 && valid_offset(seconds / 60)
            ? static_cast<std::int16_t>(seconds / 60) : unknown_offset;
    }

    // Consecutive half-open UTC nanosecond ranges share their endpoints.
    struct OffsetSchedule {
        std::array<std::uint64_t, 4> edges{};
        std::array<std::int16_t, 3> minutes{};
        std::uint16_t count{};

        bool valid() const noexcept
        {
            if (!count || count > minutes.size())
                return false;
            for (unsigned i = 0; i < count; ++i)
                if (edges[i] >= edges[i+1] || !valid_offset(minutes[i]))
                    return false;
            return true;
        }

        std::int16_t at(std::uint64_t utc_ns) const noexcept
        {
            if (valid() && utc_ns >= edges[0])
                for (unsigned i = 0; i < count; ++i)
                    if (utc_ns < edges[i+1])
                        return minutes[i];
            return unknown_offset;
        }

        bool operator==(const OffsetSchedule&) const = default;
    };

    inline std::int64_t unix_seconds() noexcept
    {
        using namespace std::chrono;
        return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
    }

    using OffsetProvider = std::int16_t (*)(std::int64_t) noexcept;
    [[nodiscard]] OffsetProvider system_provider() noexcept;

    // Initialization and daemon maintenance only, always outside storage
    // ownership. The provider accepts whole UTC seconds. One transition per
    // 15-minute probe interval is assumed. Never interpolate offset values.
    template<class Provider>
    OffsetSchedule prepare_offsets(std::int64_t now, Provider sample, const OffsetSchedule& prior = {}) noexcept
    {
        constexpr std::int64_t hour = 3600;
        constexpr std::int64_t horizon = 48 * hour;
        if (now < 0 || now > INT64_MAX / static_cast<std::int64_t>(second_ns) - horizon)
            return {};
        const auto ns = [](std::int64_t s) { return static_cast<std::uint64_t>(s) * second_ns; };
        if (prior.valid() && prior.edges[0] <= ns(now) && prior.edges[prior.count] >= ns(now + 25 * hour)) {
            // Check current configuration and both sides of known transitions.
            bool reuse = prior.at(ns(now)) == sample(now);
            for (unsigned i = 0; reuse && i < prior.count; ++i) {
                const auto first = static_cast<std::int64_t>(prior.edges[i] / second_ns);
                const auto last = static_cast<std::int64_t>(prior.edges[i+1] / second_ns) - 1;
                reuse = sample(first) == prior.minutes[i] && sample(last) == prior.minutes[i];
            }
            if (reuse)
                return prior;
        }

        const auto end = now + horizon;
        auto left = now > hour ? now - hour : 0;
        auto value = sample(left);
        if (!valid_offset(value))
            return {};
        OffsetSchedule result;
        result.count = 1;
        result.edges[0] = ns(left);
        result.minutes[0] = value;
        while (left < end - 1) {
            const auto right = left + 900 < end ? left + 900 : end - 1;
            const auto next = sample(right);
            if (!valid_offset(next))
                return {};
            if (next != value) {
                if (result.count == result.minutes.size())
                    return {};
                auto high = right;
                while (high - left > 1) {
                    const auto mid = left + (high - left) / 2;
                    const auto offset = sample(mid);
                    if (offset == value)
                        left = mid;
                    else if (offset == next)
                        high = mid;
                    else
                        return {};
                }
                result.edges[result.count] = ns(high);
                result.minutes[result.count++] = next;
                value = next;
            }
            left = right;
        }
        result.edges[result.count] = ns(end);
        return result;
    }

} // namespace logweaver::impl::platform
