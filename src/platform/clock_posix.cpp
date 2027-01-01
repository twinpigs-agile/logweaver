// File: src/platform/clock_posix.cpp
// SPDX-License-Identifier: Apache-2.0
#include "clock.hpp"
#include "offset.hpp"

#include <cstdlib>
#include <utility>

#include <cerrno>
#include <charconv>
#include <fcntl.h>
#include <stdexcept>
#include <system_error>
#include <time.h>
#include <unistd.h>

#ifdef __APPLE__
#include <mach/mach_time.h>
#include <stdlib.h>
#include <sys/sysctl.h>
#endif


namespace logweaver::impl::platform {

    namespace {

        constexpr std::uint64_t billion = 1000000000;

        [[noreturn]] void fail(const char* operation)
        {
            throw std::system_error(errno, std::system_category(), operation);
        }

        Uuid boot_id()
        {
            char value[64]{};
#ifdef __APPLE__
            std::size_t size = sizeof(value);
            if (sysctlbyname("kern.bootsessionuuid", value, &size, nullptr, 0) < 0)
                fail("read boot session");
#else
            const auto fd = open("/proc/sys/kernel/random/boot_id", O_RDONLY | O_CLOEXEC);
            if (fd < 0)
                fail("open boot id");
            const auto size = read(fd, value, sizeof(value));
            const int error = errno;
            close(fd);
            if (size < 0)
                throw std::system_error(error, std::system_category(), "read boot id");
#endif
            char hex[32]{};
            std::size_t used{};
            for (std::size_t i = 0; i < 36; ++i) {
                if (i == 8 || i == 13 || i == 18 || i == 23) {
                    if (value[i] != '-')
                        throw std::runtime_error("Invalid boot UUID");
                } else {
                    hex[used++] = value[i];
                }
            }
            Uuid id;
            if (std::from_chars(hex, hex + 16, id.high, 16).ptr != hex + 16 ||
                std::from_chars(hex + 16, hex + 32, id.low, 16).ptr != hex + 32 || id == Uuid{})
                throw std::runtime_error("Invalid boot UUID");
            return id;
        }

        std::uint64_t nanoseconds(clockid_t clock)
        {
            timespec sample{};
            if (clock_gettime(clock, &sample) != 0)
                fail("read clock");
            return sample.tv_sec * billion + sample.tv_nsec;
        }

    } // namespace

    static std::int16_t platform_offset(std::int64_t seconds) noexcept
    {
        if (!std::in_range<time_t>(seconds))
            return unknown_offset;
        const auto instant = static_cast<time_t>(seconds);
        tm local{};
        return localtime_r(&instant, &local) ? offset_from_seconds(local.tm_gmtoff) : unknown_offset;
    }

    OffsetProvider system_provider() noexcept
    {
        // Never change the host application's process-wide timezone.
        if (std::getenv("TZ") || access("/etc/localtime", R_OK) != 0)
            return nullptr;
        tzset();
        return platform_offset;
    }

    Uuid new_uuid()
    {
        Uuid id;
#ifdef __APPLE__
        arc4random_buf(&id, sizeof(id));
#else
        if (getentropy(&id, sizeof(id)) < 0)
            fail("generate storage UUID");
#endif
        id.high = (id.high & ~0xF000ULL) | 0x4000;
        id.low = (id.low & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;
        return id;
    }

#ifdef __APPLE__
    static mach_timebase_info_data_t time_scale()
    {
        static const auto scale = [] {
            mach_timebase_info_data_t value{};
            if (mach_timebase_info(&value) != KERN_SUCCESS || !value.denom || !value.numer)
                throw std::runtime_error("Cannot read Mach clock scale");
            return value;
        }();
        return scale;
    }
#endif

    std::uint64_t monotonic_ns()
    {
#ifdef __APPLE__
        const auto scale = time_scale();
        const auto ticks = mach_continuous_time();
        return ticks / scale.denom * scale.numer + ticks % scale.denom * scale.numer / scale.denom;
#else
        return nanoseconds(CLOCK_BOOTTIME);
#endif
    }

    ClockMetadata sample_clock()
    {
        const auto boot = boot_id();
#ifdef __APPLE__
        const auto scale = time_scale();
        const auto frequency = billion * scale.denom / scale.numer;
#else
        const auto frequency = billion;
#endif
        const auto elapsed = monotonic_ns();
        return {boot, nanoseconds(CLOCK_REALTIME) - elapsed, frequency, 0, elapsed};
    }

} // namespace logweaver::impl::platform
