// File: tests/daemon/noisy_application.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/daemon/host.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>


namespace logweaver::impl::daemon {

    // Exercise the real launcher and host with a deliberately noisy application.
    int run_application(Host& host)
    {
        if (std::filesystem::exists(control_path().parent_path() / "exit-early")) {
            std::puts("logweaverd is running");
            std::fflush(stdout);
            std::_Exit(17);
        }

        const std::string noise(128 * 1024, 'x');
        for (auto stream : {stdout, stderr}) {
            std::fputs(noise.c_str(), stream);
            std::fflush(stream);
        }
        host.prepare();
        host.ready();
        host.wait_for_stop();
        return success;
    }

} // namespace logweaver::impl::daemon
