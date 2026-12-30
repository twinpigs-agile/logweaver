// File: src/daemon/host.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "output.hpp"

#include <chrono>
#include <filesystem>
#include <string_view>


namespace logweaver::impl::daemon {

    enum class Command { automatic, foreground, background, status, stop };

    enum ExitCode {
        success = 0,
        failure = 1,
        usage = 2,
        not_running = 3,
        already_running = 4
    };

    // The platform owns all native handles, including the instance lock.
    // Report readiness only after the application has started successfully.
    struct Host {
        struct State;
        State& state;
        Destination destination;

        void prepare();
        void ready();
        // Zero polls for an already pending stop, negative waits indefinitely.
        bool wait_for_stop(std::chrono::milliseconds timeout = std::chrono::milliseconds{-1});
    };

    using Run = int (*)(Host&);

    int host(Command command, Run run);
#ifdef _WIN32
    // Private invocation of the detached process, with one inherited pipe.
    int background_child(std::string_view pipe, Run run);
#endif
    int run_application(Host& host);

    std::filesystem::path control_path();
    int report_status(Command command, bool running);

} // namespace logweaver::impl::daemon
