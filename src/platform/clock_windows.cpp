// File: src/platform/clock_windows.cpp
// SPDX-License-Identifier: Apache-2.0
#include "clock.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <stdexcept>


namespace logweaver::impl::platform {

    Uuid new_uuid()
    {
        Uuid id;
        if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&id), sizeof(id),
                            BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
            throw std::runtime_error("Cannot generate storage UUID");
        id.high = (id.high & ~0xF000ULL) | 0x4000;
        id.low = (id.low & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;
        return id;
    }

    static std::uint64_t timer_frequency()
    {
        static const auto frequency = [] {
            LARGE_INTEGER rate{};
            if (!QueryPerformanceFrequency(&rate) || rate.QuadPart <= 0)
                throw std::runtime_error("Cannot read performance frequency");
            return static_cast<std::uint64_t>(rate.QuadPart);
        }();
        return frequency;
    }

    std::uint64_t monotonic_ns()
    {
        const auto frequency = timer_frequency();
        LARGE_INTEGER ticks{};
        if (!QueryPerformanceCounter(&ticks))
            throw std::runtime_error("Cannot read performance counter");
        return ticks.QuadPart / frequency * 1000000000ULL +
               ticks.QuadPart % frequency * 1000000000ULL / frequency;
    }

    ClockMetadata sample_clock()
    {
        // SystemBootEnvironmentInformation begins with the boot session GUID.
        // Resolve the native query dynamically and fail closed if unavailable.
        using Query = LONG (NTAPI*)(ULONG, PVOID, ULONG, PULONG);
        const auto query = reinterpret_cast<Query>(
            GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation"));
        struct BootEnvironment {
            Uuid identifier;
            ULONG firmware;
            ULONGLONG flags;
        } boot{};
        if (!query || query(90, &boot, sizeof(boot), nullptr) < 0 || boot.identifier == Uuid{})
            throw std::runtime_error("Cannot read Windows boot identifier");

        const auto elapsed = monotonic_ns();
        FILETIME utc{};
        GetSystemTimePreciseAsFileTime(&utc);
        const auto intervals = (std::uint64_t{utc.dwHighDateTime} << 32) | utc.dwLowDateTime;
        const auto unix_ns = (intervals - 116444736000000000ULL) * 100;
        return {boot.identifier, unix_ns - elapsed, timer_frequency(), 0, elapsed};
    }

} // namespace logweaver::impl::platform
