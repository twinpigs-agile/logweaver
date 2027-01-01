// File: src/daemon/main.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "host.hpp"
#include "../platform/paths.hpp"

#include <cstdio>
#include <cstdlib>
#include <string_view>


namespace logweaver::impl::daemon {

    std::filesystem::path control_path()
    {
        auto file = std::filesystem::weakly_canonical(platform::resolve_paths().data_dir / "events.lw");
        file += ".lw-daemon";
        return file;
    }

    int report_status(Command command, bool running)
    {
        std::puts(!running ? "logweaverd is not running" :
                  command == Command::stop ? "logweaverd stop requested" : "logweaverd is running");
        return running ? success : not_running;
    }

} // namespace logweaver::impl::daemon


int main(int argc, char** argv)
{
    using namespace logweaver::impl::daemon;
#ifndef _WIN32
    // Only the standalone process may discard its inherited timezone override.
    // If this fails the shared provider declines to use the override.
    unsetenv("TZ");
#endif
    constexpr auto help =
        "Usage: logweaverd [--foreground | --daemon | --stop | --status | --help | --version]\n"
        "  --foreground  Run in the foreground (default outside Windows SCM)\n"
        "  --daemon      Start in the background and wait for startup\n"
        "  --stop        Request a graceful shutdown\n"
        "  --status      Check the instance for the selected storage\n"
        "  --help        Show this help\n"
        "  --version     Print the version\n";

    auto command = Command::automatic;
#ifdef _WIN32
    constexpr std::string_view startup = "--startup-pipe=";
    if (argc == 3 && std::string_view(argv[1]) == "--foreground" &&
        std::string_view(argv[2]).starts_with(startup))
        return background_child(std::string_view(argv[2]).substr(startup.size()), run_application);
#endif
    if (argc != 1) {
        const std::string_view arg = argc == 2 ? argv[1] : "";
        if (arg == "--help")
            return std::fputs(help, stdout) < 0 ? failure : success;
        if (arg == "--version")
            return std::puts("logweaverd " LOGWEAVER_VERSION) < 0 ? failure : success;
        if (arg == "--foreground")
            command = Command::foreground;
        else if (arg == "--daemon")
            command = Command::background;
        else if (arg == "--status")
            command = Command::status;
        else if (arg == "--stop")
            command = Command::stop;
        else {
            std::fputs(help, stderr);
            return usage;
        }
    }

    try {
        return host(command, run_application);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "logweaverd: %s\n", error.what());
        return failure;
    }
}
