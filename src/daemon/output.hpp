// File: src/daemon/output.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdio>


namespace logweaver::impl::daemon {

    enum class Level { info, warning, error };
    enum class Execution { foreground, posix_background, windows_background, windows_service };
    enum class Target { standard_error, local_syslog, event_log };

    // Reserve the last three bytes of an overlong line for a visible marker.
    // A cut inside a UTF-8 sequence drops the entire partial character.
    struct Message {
        char text[1024];

        template<typename... Args>
        explicit Message(const char* format, Args... args) noexcept
        {
            const int count = std::snprintf(text, sizeof text, format, args...);
            if (count < 0) {
                std::snprintf(text, sizeof text, "diagnostic details unavailable");
            } else if (static_cast<std::size_t>(count) >= sizeof text) {
                auto end = sizeof text - 4;
                while (end && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80)
                    --end;
                std::snprintf(text + end, sizeof text - end, "...");
            }
        }
    };

    constexpr Target target_for(Execution mode) noexcept
    {
        if (mode == Execution::foreground)
            return Target::standard_error;
        return mode == Execution::posix_background ? Target::local_syslog : Target::event_log;
    }

    // The owner and its context outlive synchronous calls. Failure is final.
    struct Destination {
        void* context{};
        bool (*send)(void*, Level, const char*) noexcept =
            [](void*, Level, const char* message) noexcept {
                return std::fprintf(stderr, "logweaverd: %s\n", message) >= 0;
            };

        void write(Level level, const char* message) const noexcept
        {
            send(context, level, message);
        }

        void unavailable(const char* message) const noexcept
        {
            const Message line("SYSTEM diagnostic unavailable: %s", message);
            write(Level::warning, line.text);
        }
    };

} // namespace logweaver::impl::daemon
