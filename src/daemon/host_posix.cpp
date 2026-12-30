// File: src/daemon/host_posix.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "host.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <syslog.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif


namespace logweaver::impl::daemon {

    namespace {

        bool system_log(void*, Level level, const char* message) noexcept
        {
            const int priority = level == Level::error ? LOG_ERR :
                                 level == Level::warning ? LOG_WARNING : LOG_INFO;
            syslog(LOG_DAEMON | priority, "%s", message);
            return true; // syslog has no delivery acknowledgement.
        }

        Destination destination_for(Execution mode) noexcept
        {
            return target_for(mode) == Target::local_syslog ? Destination{nullptr, system_log} : Destination{};
        }

        [[noreturn]] void fail(const char* operation)
        {
            throw std::system_error(errno, std::system_category(), operation);
        }

        struct Descriptor {
            int fd{-1};
            ~Descriptor() { if (fd >= 0) close(fd); }
        };

        // The handler only wakes poll. A signal during startup is remembered
        // even before the FIFO is open. A full FIFO already implies a stop.
        volatile std::sig_atomic_t stopping{};
        volatile std::sig_atomic_t wake_fd{-1};

        void interrupt(int)
        {
            const int saved = errno;
            stopping = 1;
            const int fd = wake_fd;
            if (fd >= 0) {
                while (write(fd, "s", 1) < 0 && errno == EINTR) {}
            }
            errno = saved;
        }

        void install_signals()
        {
            struct sigaction action{};
            sigemptyset(&action.sa_mask);
            action.sa_handler = interrupt;
            action.sa_flags = SA_RESTART;
            if (sigaction(SIGINT, &action, nullptr) || sigaction(SIGTERM, &action, nullptr))
                fail("install termination handlers");
            sigset_t set;
            sigemptyset(&set);
            sigaddset(&set, SIGINT);
            sigaddset(&set, SIGTERM);
            if (sigprocmask(SIG_UNBLOCK, &set, nullptr))
                fail("unblock termination signals");
        }

        bool fifo_exists(const std::filesystem::path& path)
        {
            struct stat info{};
            if (lstat(path.c_str(), &info) < 0) {
                if (errno == ENOENT)
                    return false;
                fail("inspect control FIFO");
            }
            if (!S_ISFIFO(info.st_mode) || info.st_nlink != 1)
                throw std::runtime_error("Invalid control FIFO");
            return true;
        }

        int control(Command command, const std::filesystem::path& path)
        {
            if (!fifo_exists(path))
                return report_status(command, false);
            // No reader after a crash. A descriptor opened before a restart
            // stays with the old FIFO and cannot stop the replacement process.
            Descriptor writer{open(path.c_str(), O_WRONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC)};
            if (writer.fd < 0) {
                if (errno == ENOENT || errno == ENXIO)
                    return report_status(command, false);
                fail("open control FIFO");
            }
            struct stat info{};
            if (fstat(writer.fd, &info) < 0 || !S_ISFIFO(info.st_mode))
                throw std::runtime_error("Invalid control FIFO");
            if (command == Command::stop) {
                while (write(writer.fd, "s", 1) < 0) {
                    if (errno == EAGAIN)
                        break;
                    if (errno == EPIPE)
                        return report_status(command, false);
                    if (errno != EINTR)
                        fail("request shutdown");
                }
            }
            return report_status(command, true);
        }

        void notify(int fd, int code)
        {
            const unsigned char status = code;
            while (write(fd, &status, 1) < 0 && errno == EINTR) {}
            close(fd);
        }

    } // namespace

    struct Host::State {
        std::filesystem::path fifo;
        int& startup;
        Descriptor reader{};
        Descriptor writer{};
        bool created{};

        ~State()
        {
            wake_fd = -1;
            struct stat opened{}, current{};
            if (created && lstat(fifo.c_str(), &current) == 0 && S_ISFIFO(current.st_mode) &&
                (reader.fd < 0 || (fstat(reader.fd, &opened) == 0 &&
                 opened.st_dev == current.st_dev && opened.st_ino == current.st_ino)))
                unlink(fifo.c_str());
        }
    };

    void Host::prepare()
    {
        const auto path = state.fifo.c_str();
        // Replace only a stale FIFO under the instance lock. Never unlink
        // the lock file itself, even after the old owner died by SIGKILL.
        if (fifo_exists(state.fifo) && unlink(path) < 0)
            fail("remove stale control FIFO");
        if (mkfifo(path, 0600) < 0)
            fail("create control FIFO");
        state.created = true;
    }

    void Host::ready()
    {
        const auto path = state.fifo.c_str();
        state.reader.fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (state.reader.fd < 0)
            fail("open control FIFO reader");
        state.writer.fd = open(path, O_WRONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (state.writer.fd < 0)
            fail("open control FIFO writer");
        wake_fd = state.writer.fd;
        if (state.startup >= 0) {
            if (dup2(STDIN_FILENO, STDERR_FILENO) < 0)
                fail("redirect stderr");
            notify(state.startup, success);
            state.startup = -1;
        }
    }

    bool Host::wait_for_stop(std::chrono::milliseconds timeout)
    {
        using namespace std::chrono;
        pollfd input{state.reader.fd, POLLIN, 0};
        const auto deadline = steady_clock::now() + timeout;
        while (!stopping) {
            const auto remaining = ceil<milliseconds>(deadline - steady_clock::now());
            const int ms = timeout.count() < 0 ? -1
                : static_cast<int>(std::max(remaining, milliseconds::zero()).count());
            const int result = poll(&input, 1, ms);
            if (result == 0)
                return stopping != 0;
            if (result < 0) {
                if (errno == EINTR)
                    continue;
                fail("wait for shutdown");
            }
            if (input.revents & POLLIN)
                return true;
            throw std::runtime_error("Control FIFO disconnected");
        }
        return true;
    }

    namespace {

        int serve(Run run, int& startup, Destination output)
        {
            install_signals();
            const auto path = control_path();
            std::filesystem::create_directories(path.parent_path());
            Descriptor lock{open(path.c_str(), O_RDWR | O_CREAT | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW, 0600)};
            if (lock.fd < 0)
                fail("open instance lock");
            struct stat info{};
            if (fstat(lock.fd, &info) < 0 || !S_ISREG(info.st_mode) || info.st_nlink != 1)
                throw std::runtime_error("Invalid instance lock");
            if (flock(lock.fd, LOCK_EX | LOCK_NB) < 0) {
                if (errno != EWOULDBLOCK)
                    fail("lock instance");
                if (startup < 0)
                    std::fputs("logweaverd is already running\n", stderr);
                else
                    output.write(Level::error, "already running");
                return already_running;
            }

            Host::State state{path.string() + ".stop", startup};
            Host instance{state, output};
            return run(instance);
        }

        void detach(int output)
        {
            if (setsid() < 0)
                fail("create session");
            const auto child = fork();
            if (child < 0)
                fail("fork daemon");
            if (child)
                _exit(0);

            // Keep the startup pipe on fd 3 and the original stderr for
            // startup diagnostics. No inherited descriptor pins a mount,
            // service socket or parent pipe after successful startup.
            if (dup2(output, 3) < 0)
                fail("move startup pipe");
#ifdef SYS_close_range
            if (syscall(SYS_close_range, 4u, ~0u, 0u) < 0)
#endif
            {
                const auto limit = sysconf(_SC_OPEN_MAX);
                if (limit < 0)
                    fail("read descriptor limit");
                for (int fd = 4; fd < limit; ++fd)
                    close(fd);
            }

            Descriptor null{open("/dev/null", O_RDWR)};
            if (null.fd < 0 || dup2(null.fd, STDIN_FILENO) < 0 || dup2(null.fd, STDOUT_FILENO) < 0)
                fail("redirect standard streams");
            if (const auto home = std::getenv("LOGWEAVER_HOME"); home && *home) {
                const auto absolute = std::filesystem::absolute(home);
                if (setenv("LOGWEAVER_HOME", absolute.c_str(), 1) < 0)
                    fail("resolve LOGWEAVER_HOME");
            }
            if (chdir("/") < 0)
                fail("change working directory");
        }

        int background(Run run)
        {
            // Ensure the pipe cannot occupy a missing standard descriptor.
            for (int fd = 0; fd < 3; ++fd)
                if (fcntl(fd, F_GETFD) == -1 && open("/dev/null", O_RDWR) < 0)
                    fail("open standard descriptor");

            int channel[2];
            if (pipe(channel) < 0)
                fail("create startup pipe");
            const auto child = fork();
            if (child < 0)
                fail("fork session leader");
            if (!child) {
                close(channel[0]);
                int startup = 3;
                int result = failure;
                const auto output = destination_for(Execution::posix_background);
                try {
                    detach(channel[1]);
                    // Detachment closes inherited descriptors above fd 3.
                    openlog("logweaverd", LOG_PID, LOG_DAEMON);
                    result = serve(run, startup, output);
                } catch (const std::exception& error) {
                    output.write(Level::error, error.what());
                }
                closelog();
                if (startup >= 0)
                    notify(startup, result);
                _exit(result);
            }
            close(channel[1]);
            while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
            unsigned char code{};
            ssize_t count;
            do {
                count = read(channel[0], &code, 1);
            } while (count < 0 && errno == EINTR);
            close(channel[0]);
            if (count != 1)
                throw std::runtime_error("Daemon exited before reporting startup");
            return code;
        }

    } // namespace

    int host(Command command, Run run)
    {
        if (std::signal(SIGPIPE, SIG_IGN) == SIG_ERR)
            fail("ignore SIGPIPE");
        if (command == Command::status || command == Command::stop)
            return control(command, control_path().string() + ".stop");
        if (command == Command::background)
            return background(run);
        int startup = -1;
        return serve(run, startup, destination_for(Execution::foreground));
    }

} // namespace logweaver::impl::daemon
