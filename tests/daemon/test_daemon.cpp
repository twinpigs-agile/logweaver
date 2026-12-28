// File: tests/daemon/test_daemon.cpp
#include "../../src/platform/clock.hpp"
#include "../../src/platform/paths.hpp"
#include "../../src/storage/storage.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <fstream>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif


namespace logweaver::impl {

    namespace {

        namespace fs = std::filesystem;
        using namespace std::chrono_literals;

        fs::path image()
        {
            auto path = platform::executable_path();
            return path.parent_path() / ("logweaverd" + path.extension().string());
        }

        class Process {
        public:
            Process(const fs::path& home, std::string option, const fs::path& executable = image())
            {
#ifdef _WIN32
                if (!SetEnvironmentVariableW(L"LOGWEAVER_HOME", home.empty() ? nullptr : home.c_str()) ||
                    !SetEnvironmentVariableW(L"LOGWEAVER_PORTABLE", L"1"))
                    throw std::system_error(GetLastError(), std::system_category());
                auto line = L"\"" + executable.native() + L"\" " + std::wstring(option.begin(), option.end());
                STARTUPINFOW startup{};
                startup.cb = sizeof(startup);
                PROCESS_INFORMATION process{};
                const auto flags = option == "--foreground" && GetConsoleCP()
                    ? CREATE_NEW_PROCESS_GROUP : CREATE_NO_WINDOW;
                if (!CreateProcessW(executable.c_str(), line.data(), nullptr, nullptr, FALSE,
                                    flags, nullptr, nullptr, &startup, &process))
                    throw std::system_error(GetLastError(), std::system_category());
                CloseHandle(process.hThread);
                handle_ = process.hProcess;
                pid = process.dwProcessId;
#else
                pid = fork();
                if (pid < 0)
                    throw std::system_error(errno, std::system_category());
                if (!pid) {
                    if (setenv("LOGWEAVER_HOME", home.c_str(), 1) || setenv("LOGWEAVER_PORTABLE", "1", 1))
                        _exit(126);
                    execl(executable.c_str(), "logweaverd", option.empty() ? nullptr : option.c_str(), nullptr);
                    _exit(127);
                }
#endif
            }

            Process(const Process&) = delete;
            Process& operator=(const Process&) = delete;

            ~Process()
            {
                if (!waited_)
                    crash();
#ifdef _WIN32
                CloseHandle(handle_);
#endif
            }

            int wait()
            {
#ifdef _WIN32
                DWORD code;
                if (WaitForSingleObject(handle_, 10000) != WAIT_OBJECT_0 || !GetExitCodeProcess(handle_, &code))
                    return -1;
                waited_ = true;
                return static_cast<int>(code);
#else
                int status;
                pid_t result;
                do {
                    result = waitpid(pid, &status, 0);
                } while (result < 0 && errno == EINTR);
                waited_ = true;
                return result == pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
            }

            void crash()
            {
#ifdef _WIN32
                EXPECT_TRUE(TerminateProcess(handle_, 99));
#else
                EXPECT_EQ(kill(pid, SIGKILL), 0);
#endif
                EXPECT_NE(wait(), 0);
            }

#ifdef _WIN32
            DWORD pid{};
#else
            pid_t pid{};
#endif

        private:
            bool waited_{};
#ifdef _WIN32
            HANDLE handle_{};
#endif
        };

        bool status_is(const fs::path& home, int expected, const fs::path& executable = image())
        {
            const auto limit = std::chrono::steady_clock::now() + 5s;
            do {
                if (Process(home, "--status", executable).wait() == expected)
                    return true;
                std::this_thread::sleep_for(20ms);
            } while (std::chrono::steady_clock::now() < limit);
            return false;
        }

        class DaemonTest : public ::testing::Test {
        protected:
            const fs::path home = fs::temp_directory_path() /
                ("LogWeaverDaemon" + std::to_string(platform::new_uuid().low));
            bool created{};

            void SetUp() override
            {
                created = fs::create_directory(home);
                ASSERT_TRUE(created);
                ASSERT_TRUE(std::ofstream(home / "logweaver.conf") <<
                            "[buffers]\n0=4K\n1=16K\n[routing]\nsystem=1\n"
                            "fatal=0\ncritical=0\nerror=0\nwarning=0\ninfo=0\ndebug=0\ntrace=0\n");
            }

            void TearDown() override
            {
                if (created)
                    fs::remove_all(home);
            }

            void lifecycle(std::initializer_list<std::string_view> messages, std::uint64_t pid = 0)
            {
                Storage storage(home / "events.lw");
                auto access = storage.lock();
                ASSERT_EQ(access->validate(), RingError::none);
                ASSERT_EQ(access->counter(), messages.size());
                const auto system = access->buffer(1);
                ASSERT_TRUE(system);
                ASSERT_EQ(system->count(), messages.size());
                const auto metadata = access->metadata();
                ASSERT_TRUE(metadata);
                auto message = messages.begin();
                for (const auto& record : *system) {
                    EXPECT_EQ(record.severity(), Severity::system);
                    EXPECT_EQ(record.tag(), "logweaverd");
                    EXPECT_EQ(record.message(), *message++);
                    EXPECT_EQ(record.time_base(), metadata->clock.time_base);
                    EXPECT_GT(record.pid(), 0u);
                    if (pid)
                        EXPECT_EQ(record.pid(), pid);
                }
            }
        };

        TEST_F(DaemonTest, CliAndStoppedStatusDoNotOpenStorage)
        {
            EXPECT_EQ(Process(home, "--help").wait(), 0);
            EXPECT_EQ(Process(home, "--version").wait(), 0);
            EXPECT_EQ(Process(home, "--unknown").wait(), 2);
            EXPECT_EQ(Process(home, "--status").wait(), 3);
            EXPECT_EQ(Process(home, "--stop").wait(), 3);
            EXPECT_FALSE(fs::exists(home / "events.lw"));
        }

        TEST_F(DaemonTest, ForegroundOwnsOneInstanceUntilGracefulShutdown)
        {
            Process server(home, "--foreground");
            ASSERT_TRUE(status_is(home, 0));
            EXPECT_EQ(Process(home / ".", "--foreground").wait(), 4);
            EXPECT_EQ(Process(home, "--daemon").wait(), 4);
            EXPECT_EQ(Process(home, "--status").wait(), 0);
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            EXPECT_EQ(server.wait(), 0);
            EXPECT_EQ(Process(home, "--status").wait(), 3);
            lifecycle({"started", "stopped"}, server.pid);
        }

        TEST_F(DaemonTest, BackgroundReportsReadinessAndDoesNotBlockOtherStorage)
        {
            const auto other = home / "other";
            fs::create_directory(other);
            fs::copy_file(home / "logweaver.conf", other / "logweaver.conf");
            Process foreground(other, "");
            ASSERT_TRUE(status_is(other, 0));
            ASSERT_EQ(Process(home, "--daemon").wait(), 0);
            EXPECT_EQ(Process(home, "--status").wait(), 0);
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            ASSERT_TRUE(status_is(home, 3));
            EXPECT_EQ(Process(other, "--status").wait(), 0);
            ASSERT_EQ(Process(other, "--stop").wait(), 0);
            EXPECT_EQ(foreground.wait(), 0);
            lifecycle({"started", "stopped"});
        }

        TEST_F(DaemonTest, BackgroundStartupFailureReachesLauncher)
        {
            std::ofstream(home / "logweaver.conf") << "invalid\n";
            EXPECT_EQ(Process(home, "--daemon").wait(), 1);
            EXPECT_EQ(Process(home, "--foreground").wait(), 1);
            EXPECT_EQ(Process(home, "--status").wait(), 3);
            EXPECT_FALSE(fs::exists(home / "events.lw"));
        }

        TEST_F(DaemonTest, UnwritableDiagnosticsDoNotChangeStartupOrExitStatus)
        {
            // This valid system ring fits only a record with empty fields.
            constexpr std::array<std::uint64_t, 2> sizes{4096, RingBuffer::minimum_size};
            Storage storage(home / "events.lw", sizes, SeverityMapping{1});
            {
                auto access = storage.lock();
                ASSERT_EQ(access->write_system({.message = "x"}).error, RingError::record_too_large);
            }

            Process server(home, "--foreground");
            ASSERT_TRUE(status_is(home, 0));
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            EXPECT_EQ(server.wait(), 0);
            ASSERT_EQ(Process(home, "--daemon").wait(), 0);
            EXPECT_EQ(Process(home, "--status").wait(), 0);
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            ASSERT_TRUE(status_is(home, 3));

            auto access = storage.lock();
            EXPECT_FALSE(access.was_abandoned());
            EXPECT_EQ(access->validate(), RingError::none);
            EXPECT_EQ(access->counter(), 0u);
            EXPECT_EQ(access->write({.message = "client"}).error, RingError::none);
            EXPECT_EQ(access->counter(), 1u);
        }

        TEST_F(DaemonTest, DamagedStorageStillPreventsStartup)
        {
            const auto file = home / "events.lw";
            std::ofstream(file, std::ios::binary) << "damaged";
            EXPECT_EQ(Process(home, "--daemon").wait(), 1);
            EXPECT_EQ(Process(home, "--foreground").wait(), 1);
            EXPECT_EQ(Process(home, "--status").wait(), 3);
            std::string original;
            ASSERT_TRUE(std::ifstream(file) >> original);
            EXPECT_EQ(original, "damaged");
        }

        TEST_F(DaemonTest, ForcedTerminationReleasesInstanceWithoutFalseShutdown)
        {
            Process first(home, "--foreground");
            ASSERT_TRUE(status_is(home, 0));
            first.crash();
            EXPECT_EQ(Process(home, "--status").wait(), 3);
            EXPECT_EQ(Process(home, "--stop").wait(), 3);
            Process second(home, "--foreground");
            ASSERT_TRUE(status_is(home, 0));
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            EXPECT_EQ(second.wait(), 0);
            lifecycle({"started", "started", "stopped"});
        }

        TEST_F(DaemonTest, PortableInstanceFollowsExecutable)
        {
            const auto copy = home / image().filename();
            fs::copy_file(image(), copy);
            fs::create_directory(home / "logweaver");
            fs::copy_file(home / "logweaver.conf", home / "logweaver/logweaver.conf");
            Process portable({}, "--foreground", copy);
            ASSERT_TRUE(status_is({}, 0, copy));
            EXPECT_EQ(Process(home, "--status").wait(), 3);
            ASSERT_EQ(Process({}, "--stop", copy).wait(), 0);
            EXPECT_EQ(portable.wait(), 0);
            EXPECT_TRUE(fs::exists(home / "logweaver/events.lw"));
            EXPECT_FALSE(fs::exists(home / "events.lw"));
        }

#ifdef _WIN32
        TEST_F(DaemonTest, BackgroundReadinessIsIndependentOfStandardStreams)
        {
            const auto noisy = image().parent_path() / "logweaver_noisy_host.exe";
            // An early exit after printing the former success line is a failure.
            std::ofstream(home / "exit-early") << "yes";
            EXPECT_EQ(Process(home, "--daemon", noisy).wait(), 1);
            EXPECT_EQ(Process(home, "--status", noisy).wait(), 3);
            fs::remove(home / "exit-early");
            // Large diagnostics on both streams cannot stall or mask readiness.
            ASSERT_EQ(Process(home, "--daemon", noisy).wait(), 0);
            EXPECT_EQ(Process(home, "--status", noisy).wait(), 0);
            ASSERT_EQ(Process(home, "--stop", noisy).wait(), 0);
            EXPECT_TRUE(status_is(home, 3, noisy));
        }

        TEST_F(DaemonTest, ConsoleBreakRunsShutdown)
        {
            if (!GetConsoleCP())
                GTEST_SKIP() << "No console for group-directed Ctrl+Break";
            Process server(home, "--foreground");
            ASSERT_TRUE(status_is(home, 0));
            ASSERT_TRUE(GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, server.pid));
            EXPECT_EQ(server.wait(), 0);
            lifecycle({"started", "stopped"}, server.pid);
        }
#else
        TEST_F(DaemonTest, BothTerminationSignalsRunShutdown)
        {
            for (int signal : {SIGTERM, SIGINT}) {
                Process server(home, "--foreground");
                ASSERT_TRUE(status_is(home, 0));
                ASSERT_EQ(kill(server.pid, signal), 0);
                EXPECT_EQ(server.wait(), 0);
            }
            lifecycle({"started", "stopped", "started", "stopped"});
        }

        TEST_F(DaemonTest, NeverReplaceOrWriteToAnUnrelatedControlFile)
        {
            const auto path = home / "events.lw.lw-daemon.stop";
            std::ofstream(path) << "sentinel";
            EXPECT_EQ(Process(home, "--foreground").wait(), 1);
            EXPECT_EQ(Process(home, "--stop").wait(), 1);
            std::string value;
            ASSERT_TRUE(std::ifstream(path) >> value);
            EXPECT_EQ(value, "sentinel");
            lifecycle({"Invalid control FIFO"});
        }
#endif

    } // namespace

} // namespace logweaver::impl
