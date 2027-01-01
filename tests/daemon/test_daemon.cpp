// File: tests/daemon/test_daemon.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "sql.hpp"
#include "../../src/daemon/daemonconfig.hpp"
#include "../../src/ini.hpp"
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
        using daemon::DaemonConfig;
        using daemon::Sql;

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

        bool eventually(auto predicate)
        {
            const auto limit = std::chrono::steady_clock::now() + 5s;
            do {
                if (predicate())
                    return true;
                std::this_thread::sleep_for(20ms);
            } while (std::chrono::steady_clock::now() < limit);
            return false;
        }

        bool status_is(const fs::path& home, int expected, const fs::path& executable = image())
        {
            return eventually([&] { return Process(home, "--status", executable).wait() == expected; });
        }

        bool committed(const fs::path& directory, int ring, sqlite3_int64 counter)
        {
            const auto query = "SELECT counter FROM checkpoints WHERE ring=" + std::to_string(ring);
            return eventually([&] {
                try {
                    return Sql(directory / "logweaver.db").integer(query.c_str()) >= counter;
                } catch (const std::runtime_error&) {
                    // The database file, schema or row may still be pending.
                    return false;
                }
            });
        }

        sqlite3_int64 count_events(const fs::path& directory, const std::string& condition)
        {
            return Sql(directory / "logweaver.db").integer(
                ("SELECT count(*) FROM events WHERE " + condition).c_str());
        }

        std::size_t diagnostics(Storage& storage, std::string_view prefix)
        {
            auto access = storage.lock();
            const auto system = access->buffer(1);
            if (!system)
                throw std::runtime_error("Missing system ring");
            std::size_t count{};
            for (const auto& record : *system) {
                if (record.tag() == "logweaverd" && record.message().starts_with(prefix))
                    ++count;
            }
            return count;
        }

        class DaemonTest : public ::testing::Test {
        protected:
            const fs::path home = fs::temp_directory_path() /
                ("LogWeaverDaemon" + std::to_string(platform::new_uuid().low));
            const fs::path config = home / "logweaverd.conf";
            const fs::path database = home / "database";
            const fs::path client = image().parent_path() / ("logweaver_example_cpp" + image().extension().string());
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

        TEST_F(DaemonTest, DefaultsAndExampleUseDataDirectory)
        {
            const auto examples = fs::path(__FILE__).parent_path().parent_path().parent_path() / "examples";
            for (const auto& directory : {home, examples}) {
                const auto settings = DaemonConfig::load({directory, home / "data"});
                EXPECT_EQ(settings.driver, "sqlite");
                EXPECT_EQ(settings.directory, home / "data/database");
                EXPECT_EQ(settings.interval, 1000ms);
                EXPECT_EQ(settings.sqlite.retention_days, 0u);
                EXPECT_EQ(settings.maintenance_budget, 50ms);
                EXPECT_FALSE(settings.rpc_enabled);
            }
            ASSERT_EQ(Process(home, "", client).wait(), 0);
            Process server(home, "--foreground");
            ASSERT_TRUE(committed(database, 1, 3));
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            ASSERT_EQ(server.wait(), 0);
            EXPECT_EQ(count_events(database, "ring=0 AND tag='example'"), 2);
            EXPECT_EQ(count_events(database, "ring=1 AND message='started'"), 1);
        }

        TEST_F(DaemonTest, ConfigOverridesAndAbsoluteDirectory)
        {
            std::ofstream(config, std::ios::binary) <<
                "\xEF\xBB\xBF[collector]\r\n interval_ms = 42 ; ms\r\n[database]\r\n"
                "driver = sqlite # comment\r\ndirectory = nested dir/logs\r\n"
                "retention_days = 2\r\nmaintenance_budget_ms = 20\r\n[rpc]\r\nenabled = 1\r\n";
            const auto settings = DaemonConfig::load({home, home / "data"});
            EXPECT_EQ(settings.interval, 42ms);
            EXPECT_TRUE(settings.rpc_enabled);
            EXPECT_EQ(settings.directory, home / "data/nested dir/logs");
            EXPECT_EQ(settings.sqlite.retention_days, 2u);
            EXPECT_EQ(settings.maintenance_budget, 20ms);

            const auto path = (home / u8"logs-\u03bb").u8string();
            std::ofstream(config) << "[database]\ndirectory=" << reinterpret_cast<const char*>(path.c_str());
            EXPECT_EQ(DaemonConfig::load({home, home / "other"}).directory, fs::path(path));
        }

        TEST_F(DaemonTest, BadSettingsAreFatalBeforeReadiness)
        {
            for (const auto* invalid : {
                    "driver=sqlite", "[unknown]", "[collector]\ndriver=sqlite",
                    "[collector]\ninterval_ms=0", "[collector]\ninterval_ms=2147483648",
                    "[collector]\ninterval_ms=5ms", "[database]\ndirectory=",
                    "[database]\nmaintenance_budget_ms=0", "[database]\nretention_days=-1",
                    "[database]\nretention_days=18446744073709551616", "[database]\nmaintenance_budget_ms=2147483648",
                    "[rpc]\nenabled=2", "[rpc]\nenabled=true", "[rpc]\nenabled=0\nenabled=1",
                    "[rpc]\naddress=127.0.0.1", "[rpc]\nport=1234",
                    "[database]\nunknown=1", "[database]\n[database]",
                    "[database]\ndirectory=a\ndirectory=b"}) {
                SCOPED_TRACE(invalid);
                std::ofstream(config) << invalid;
                EXPECT_THROW(static_cast<void>(DaemonConfig::load({home, home})), ConfigError);
            }
            std::ofstream(config) << "[database]\ndriver=other\n";
            EXPECT_EQ(Process(home, "--daemon").wait(), 1);
            EXPECT_EQ(Process(home, "--foreground").wait(), 1);
            EXPECT_EQ(Process(home, "--status").wait(), 3);
            EXPECT_FALSE(fs::exists(database));
            Storage storage(home / "events.lw");
            EXPECT_EQ(diagnostics(storage, "logweaverd.conf:2: unsupported database driver other"), 2u);
        }

        TEST_F(DaemonTest, PublicClientPersistsMultipleRingsAndResumesAfterRestart)
        {
            std::ofstream(home / "logweaver.conf") <<
                "[buffers]\n0=4K\n1=16K\n2=8K\n[routing]\nsystem=1\n"
                "fatal=0\ncritical=0\nerror=0\nwarning=0\ninfo=0\ndebug=2\ntrace=2\n";
            std::ofstream(config) << "[collector]\ninterval_ms=30\n[database]\ndirectory=archive\n"
                                     "retention_days=7\nmaintenance_budget_ms=5\n";
            const auto archive = home / "archive";
            Process first(home, "--foreground");
            ASSERT_TRUE(committed(archive, 1, 1));
            ASSERT_EQ(Process(home, "", client).wait(), 0);
            // Rings commit independently. One pass can see the second write after scanning ring 0.
            ASSERT_TRUE(committed(archive, 0, 2));
            ASSERT_TRUE(committed(archive, 2, 3));
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            ASSERT_EQ(first.wait(), 0);
            EXPECT_FALSE(fs::exists(database));
            EXPECT_EQ(count_events(archive, "ring=0 AND tag='example' AND message='Started'"), 1);
            EXPECT_EQ(count_events(archive, "ring=2 AND message='Packet received' AND "
                                            "format='application/octet-stream' AND blob=X'000100FF'"), 1);

            ASSERT_EQ(Process(home, "", client).wait(), 0);
            Process second(home, "--foreground");
            ASSERT_TRUE(committed(archive, 1, 7));
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            ASSERT_EQ(second.wait(), 0);
            Sql metadata(archive / "logweaver.db");
            EXPECT_EQ(metadata.integer("SELECT counter FROM checkpoints WHERE ring=0"), 5);
            EXPECT_EQ(metadata.integer("SELECT counter FROM checkpoints WHERE ring=2"), 6);
            EXPECT_EQ(count_events(archive, "tag='example'"), 4);
            EXPECT_EQ(count_events(archive, "ring=1 AND message='stopped'"), 1);
            EXPECT_EQ(count_events(archive, "1"), 7);
        }

        TEST_F(DaemonTest, CleanupRunsAfterCollectionAndRechecksLateArrivals)
        {
            std::ofstream(config) << "[collector]\ninterval_ms=25\n[database]\nretention_days=1\n";
            Process server(home, "--foreground");
            ASSERT_TRUE(committed(database, 1, 1));
            Storage storage(home / "events.lw");
            for (counter_t round = 1; round <= 2; ++round) {
                ASSERT_TRUE(storage.lock()->write(0, {.time_base = 1, .message = "expired"}));
                ASSERT_TRUE(storage.lock()->write(0, {.time_base = 4'102'444'800'000'000'000ULL, .message = "keep"}));
                ASSERT_TRUE(committed(database, 0, 1 + 2 * round));
                ASSERT_TRUE(eventually([&] { return count_events(database, "message='expired'") == 0; }));
                EXPECT_EQ(count_events(database, "message='keep'"), round);
            }
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            EXPECT_EQ(server.wait(), 0);
        }

        TEST_F(DaemonTest, CleanupFailureDoesNotUndoCollectionOrPreventTheNextPass)
        {
            std::ofstream(config) << "[collector]\ninterval_ms=25\n[database]\nretention_days=1\n";
            Process server(home, "--foreground");
            ASSERT_TRUE(committed(database, 1, 1));
            Storage storage(home / "events.lw");
            Sql sql(database / "logweaver.db");
            sql.exec("PRAGMA busy_timeout=2000;"
                     "CREATE TRIGGER block BEFORE DELETE ON events BEGIN SELECT RAISE(ABORT,'busy'); END");
            ASSERT_TRUE(storage.lock()->write(0, {.time_base = 1, .message = "expired"}));
            ASSERT_TRUE(eventually([&] { return diagnostics(storage, "database unavailable:") == 1; }));
            EXPECT_EQ(sql.integer("SELECT counter FROM checkpoints WHERE ring=0"), 2);
            EXPECT_EQ(sql.integer("SELECT count(*) FROM events WHERE message='expired'"), 1);
            ASSERT_TRUE(storage.lock()->write(0, {.time_base = 4'102'444'800'000'000'000ULL, .message = "new"}));
            ASSERT_TRUE(committed(database, 0, 4));
            EXPECT_EQ(sql.integer("SELECT count(*) FROM events WHERE message='new'"), 1);
            EXPECT_EQ(diagnostics(storage, "database unavailable:"), 1u);
            EXPECT_EQ(diagnostics(storage, "database recovered"), 0u);
            sql.exec("DROP TRIGGER block");
            ASSERT_TRUE(eventually([&] { return diagnostics(storage, "database recovered") == 1; }));
            EXPECT_EQ(sql.integer("SELECT count(*) FROM events WHERE message='expired'"), 0);
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            EXPECT_EQ(server.wait(), 0);
        }

        TEST_F(DaemonTest, InitialDatabaseFailureRetriesWithoutFlooding)
        {
            std::ofstream(config) << "[collector]\ninterval_ms=25\n";
            std::ofstream(database) << "temporarily unavailable";
            Process server(home, "--foreground");
            ASSERT_TRUE(status_is(home, 0));
            Storage storage(home / "events.lw");
            ASSERT_TRUE(eventually([&] { return diagnostics(storage, "database unavailable:") == 1; }));
            ASSERT_EQ(Process(home, "", client).wait(), 0);
            std::this_thread::sleep_for(150ms);
            EXPECT_EQ(diagnostics(storage, "database unavailable:"), 1u);
            EXPECT_EQ(diagnostics(storage, "database recovered"), 0u);
            ASSERT_TRUE(fs::remove(database));
            ASSERT_TRUE(committed(database, 1, 5));
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            ASSERT_EQ(server.wait(), 0);
            EXPECT_EQ(count_events(database, "tag='example'"), 2);
            EXPECT_EQ(count_events(database, "message LIKE 'database unavailable:%'"), 1);
            EXPECT_EQ(count_events(database, "message='database recovered'"), 1);
            EXPECT_EQ(diagnostics(storage, "database recovered"), 1u);
        }

        TEST_F(DaemonTest, RetriesAtomicSnapshotsAndReportsEachOutageOnce)
        {
            std::ofstream(config) << "[collector]\ninterval_ms=40\n";
            Process server(home, "--foreground");
            ASSERT_TRUE(committed(database, 1, 1));
            Storage storage(home / "events.lw");
            Sql metadata(database / "logweaver.db");
            // Schema changes in this test can overlap the daemon's next retry.
            metadata.exec("PRAGMA busy_timeout=2000");
            for (std::size_t episode = 1; episode <= 2; ++episode) {
                // Failure at the checkpoint must also roll back the event inserts.
                metadata.exec("CREATE TRIGGER block BEFORE INSERT ON checkpoints WHEN NEW.ring=0 "
                              "BEGIN SELECT RAISE(ABORT,'offline'); END");
                ASSERT_EQ(Process(home, "", client).wait(), 0);
                ASSERT_TRUE(eventually([&] { return diagnostics(storage, "database unavailable:") >= episode; }));
                std::this_thread::sleep_for(140ms);
                EXPECT_EQ(diagnostics(storage, "database unavailable:"), episode);
                EXPECT_EQ(diagnostics(storage, "database recovered"), episode - 1);
                EXPECT_EQ(metadata.integer("SELECT coalesce(max(counter),0) FROM checkpoints WHERE ring=0"),
                          episode == 1 ? 0 : 3);
                EXPECT_EQ(metadata.integer("SELECT count(*) FROM events WHERE ring=0"), (episode - 1) * 2);
                metadata.exec("DROP TRIGGER block");
                ASSERT_TRUE(committed(database, 1, 1 + 4 * episode));
                EXPECT_EQ(diagnostics(storage, "database recovered"), episode);
            }
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            ASSERT_EQ(server.wait(), 0);
            EXPECT_EQ(metadata.integer("SELECT counter FROM checkpoints WHERE ring=0"), 7);
            EXPECT_EQ(count_events(database, "tag='example'"), 4);
            EXPECT_EQ(count_events(database, "message='database recovered'"), 2);
            EXPECT_EQ(count_events(database, "message LIKE 'database unavailable:%'"), 2);
        }

        TEST_F(DaemonTest, ReusedIdentityDoesNotInterruptCollectionOrStartAnOutage)
        {
            std::ofstream(config) << "[collector]\ninterval_ms=30\n";
            ASSERT_EQ(Process(home, "", client).wait(), 0);
            {
                Process first(home, "--foreground");
                ASSERT_TRUE(committed(database, 1, 3));
                ASSERT_EQ(Process(home, "--stop").wait(), 0);
                ASSERT_EQ(first.wait(), 0);
            }
            // Keep the checkpoint at 2 intact, but simulate different
            // committed history for the older live identity.
            const auto file = database / "logweaver.db";
            Sql(file).exec("UPDATE events SET record_crc=(record_crc+1)%4294967296 WHERE counter=1");
            const auto crc = Sql(file).integer("SELECT record_crc FROM events WHERE counter=1");
            Process resumed(home, "--foreground");
            ASSERT_TRUE(status_is(home, 0));
            ASSERT_TRUE(committed(database, 1, 6));
            ASSERT_EQ(Process(home, "", client).wait(), 0);
            ASSERT_TRUE(committed(database, 0, 8));
            EXPECT_EQ(Process(home, "--status").wait(), 0);
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            ASSERT_EQ(resumed.wait(), 0);
            EXPECT_EQ(Sql(file).integer("SELECT record_crc FROM events WHERE counter=1"), crc);
            EXPECT_EQ(count_events(database, "tag='example'"), 4);
            EXPECT_EQ(count_events(database, "message LIKE 'event identity collision:%'"), 1);
            EXPECT_EQ(count_events(database, "message LIKE 'database unavailable:%'"), 0);
            EXPECT_EQ(count_events(database, "message='database recovered'"), 0);
        }

        TEST_F(DaemonTest, InconsistentCheckpointStopsBeforeReadinessWithoutRetrying)
        {
            ASSERT_EQ(Process(home, "", client).wait(), 0);
            Process server(home, "--foreground");
            ASSERT_TRUE(committed(database, 1, 3));
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            ASSERT_EQ(server.wait(), 0);
            Sql(database / "logweaver.db").exec("UPDATE checkpoints SET record_crc=record_crc+1 WHERE ring=0");
            EXPECT_EQ(Process(home, "--foreground").wait(), 1);
            EXPECT_EQ(Process(home, "--status").wait(), 3);
            EXPECT_EQ(count_events(database, "tag='example'"), 2);
            Storage storage(home / "events.lw");
            auto access = storage.lock();
            const auto last = access->buffer(1)->last();
            ASSERT_TRUE(last);
            EXPECT_EQ(last->record.severity(), Severity::system);
            EXPECT_NE(last->record.message().find("checkpoint CRC mismatch ring=0 counter=2"), std::string_view::npos);
            EXPECT_EQ(access->buffer(0)->count(), 2u);
        }

        TEST_F(DaemonTest, StopInterruptsLongWaitWithoutStartingAnotherPass)
        {
            std::ofstream(config) << "[collector]\ninterval_ms=60000\n";
            Process server(home, "--foreground");
            ASSERT_TRUE(committed(database, 1, 1));
            ASSERT_EQ(Process(home, "", client).wait(), 0);
            const auto start = std::chrono::steady_clock::now();
            ASSERT_EQ(Process(home, "--stop").wait(), 0);
            ASSERT_EQ(server.wait(), 0);
            EXPECT_LT(std::chrono::steady_clock::now() - start, 3s);
            EXPECT_EQ(count_events(database, "1"), 1);
        }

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
            SeverityMapping routes{};
            routes[static_cast<std::size_t>(Severity::system)] = 1;
            Storage storage(home / "events.lw", sizes, routes);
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
