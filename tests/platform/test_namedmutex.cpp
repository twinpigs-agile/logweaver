// File: tests/platform/test_namedmutex.cpp
// SPDX-License-Identifier: Apache-2.0
#include "process.hpp"
#include "../../src/platform/namedmutex.hpp"
#include "../../src/platform/mutexname.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <new>
#include <thread>


namespace logweaver::impl {

    namespace {

        using test::Child;
        using test::die;
        using Acquisition = NamedMutex::Acquisition;
        namespace fs = std::filesystem;

        constexpr int died = 42;
        constexpr int workers = 4;
        bool interrupt_initialization = false;

        static_assert(!std::is_copy_constructible_v<NamedMutex::Guard>);
        static_assert(!std::is_move_constructible_v<NamedMutex::Guard>);
        static_assert(noexcept(std::declval<NamedMutex&>().lock()));

        fs::path workspace(const std::string& name)
        {
            return fs::temp_directory_path() / name;
        }

        void wait_for_workers(const fs::path& root)
        {
            for (int i = 0; i < workers; ++i)
                while (!fs::exists(root / std::to_string(i)))
                    std::this_thread::yield();
        }

        int contend(const std::string& action, const std::string& name)
        {
            const auto root = workspace(name);
            const bool waiting = action.front() == 'w';
            if (!waiting) {
                // Rendezvous before any worker opens the mutex.
                fs::create_directory(root / action.substr(1));
                wait_for_workers(root);
            }

            NamedMutex mutex(name);
            if (waiting)
                fs::create_directory(root / action.substr(1));
            for (int i = 0; i < 50; ++i) {
                auto guard = mutex.lock();
                if (!guard.owns_lock() || !fs::create_directory(root / "occupied"))
                    return 10;
                if (action.front() != 'c' && !fs::exists(root / "repaired")) {
                    if (guard.status() != Acquisition::abandoned)
                        return 11;
                    fs::create_directory(root / "repaired");
                    guard.complete_recovery();
                } else if (guard.status() != Acquisition::normal) {
                    return 12;
                }
                std::this_thread::yield();
                if (!fs::remove(root / "occupied"))
                    return 13;
            }
            return 0;
        }

        int child_main(const std::string& action, const std::string& name)
        {
            if (action.size() == 2)
                return contend(action, name);
            interrupt_initialization = action == "init";
            NamedMutex mutex(name);
            auto guard = mutex.lock();
            const bool normal = action == "normal" || action == "die" || action == "hold";
            if (guard.status() != (normal ? Acquisition::normal : Acquisition::abandoned))
                return 1;
            if (action == "hold") {
                const auto root = workspace(name);
                fs::create_directory(root / "locked");
                wait_for_workers(root);
                die(died);
            }
            if (action == "repair" || action == "dieCompleted")
                guard.complete_recovery();
            if (action == "die" || action == "dieRepairing" || action == "dieCompleted")
                die(died);
            return 0;
        }

        class NamedMutexTest : public ::testing::Test {

        protected:

            const std::string name = "LogWeaverTest" + std::to_string(
                std::chrono::high_resolution_clock::now().time_since_epoch().count())
                + ::testing::UnitTest::GetInstance()->current_test_info()->name();

            void TearDown() override
            {
                // All test processes have exited and all guards are gone.
                fs::remove(detail::mutex_path(name));
            }

            void race(char mode)
            {
                const auto root = workspace(name);
                ASSERT_TRUE(fs::create_directory(root));
                std::unique_ptr<Child> owner;
                if (mode == 'w') {
                    owner = std::make_unique<Child>("hold", name);
                    while (!fs::exists(root / "locked"))
                        std::this_thread::yield();
                }
                std::array<std::unique_ptr<Child>, workers> processes;
                for (int i = 0; i < workers; ++i)
                    processes[i] = std::make_unique<Child>(mode + std::to_string(i), name);
                if (owner) {
                    EXPECT_EQ(owner->wait(), died);
                    EXPECT_TRUE(fs::remove(root / "locked"));
                }
                for (const auto& child : processes)
                    EXPECT_EQ(child->wait(), 0);
                for (int i = 0; i < workers; ++i)
                    fs::remove(root / std::to_string(i));
                EXPECT_EQ(fs::remove(root / "repaired"), mode != 'c');
                EXPECT_TRUE(fs::remove(root));
            }
        };

        TEST_F(NamedMutexTest, NormalReleaseAndIndependentNames)
        {
            EXPECT_THROW(NamedMutex{""}, std::invalid_argument);
            EXPECT_THROW(NamedMutex{std::string(81, 'a')}, std::invalid_argument);
            const auto other = name + "/B";
            {
                NamedMutex mutex(name);
                NamedMutex independent(other);
                auto guard = mutex.lock();
                EXPECT_TRUE(guard.owns_lock());
                EXPECT_FALSE(guard.error());
                EXPECT_EQ(guard.status(), Acquisition::normal);
                EXPECT_EQ(independent.lock().status(), Acquisition::normal);
            }
            EXPECT_EQ(Child("normal", name).wait(), 0);
            fs::remove(detail::mutex_path(other));
        }

        TEST_F(NamedMutexTest, InterruptedInitialization)
        {
            ASSERT_EQ(Child("init", name).wait(), died);
            EXPECT_EQ(Child("normal", name).wait(), 0);
        }

        TEST_F(NamedMutexTest, ConcurrentFirstOpen)
        {
            race('c');
        }

        TEST_F(NamedMutexTest, AbandonedOwnerAndCompetingRepairers)
        {
            NamedMutex observer(name);
            ASSERT_EQ(Child("die", name).wait(), died);
            race('r');
            EXPECT_EQ(observer.lock().status(), Acquisition::normal);
        }

        TEST_F(NamedMutexTest, OwnerDiesWithProcessesWaiting)
        {
            race('w');
            EXPECT_EQ(Child("normal", name).wait(), 0);
        }

        TEST_F(NamedMutexTest, RecoverySurvivesLastCloseAndRepeatedFailures)
        {
            ASSERT_EQ(Child("die", name).wait(), died);
            for (int i = 0; i < 3; ++i)
                ASSERT_EQ(Child("fail", name).wait(), 0);
            ASSERT_EQ(Child("repair", name).wait(), 0);
            EXPECT_EQ(Child("normal", name).wait(), 0);
        }

        TEST_F(NamedMutexTest, DeathDuringRecoveryAndBeforeRelease)
        {
            NamedMutex mutex(name);
            for (int i = 0; i < 3; ++i) {
                ASSERT_EQ(Child("die", name).wait(), died);
                ASSERT_EQ(Child("dieRepairing", name).wait(), died);
                ASSERT_EQ(Child("dieCompleted", name).wait(), died);
                auto guard = mutex.lock();
                ASSERT_TRUE(guard.owns_lock());
                EXPECT_EQ(guard.status(), Acquisition::abandoned);
                guard.complete_recovery();
                EXPECT_EQ(guard.status(), Acquisition::abandoned);
            }
            EXPECT_EQ(Child("normal", name).wait(), 0);
        }

        TEST_F(NamedMutexTest, ExceptionDuringRepair)
        {
            NamedMutex mutex(name);
            ASSERT_EQ(Child("die", name).wait(), died);
            try {
                auto guard = mutex.lock();
                ASSERT_EQ(guard.status(), Acquisition::abandoned);
                throw 1;
            } catch (int) {
            }
            ASSERT_EQ(Child("repair", name).wait(), 0);
            EXPECT_EQ(mutex.lock().status(), Acquisition::normal);
        }

#ifdef _WIN32
        DWORD WINAPI abandon_thread(void* argument)
#else
        void* abandon_thread(void* argument)
#endif
        {
#ifdef __APPLE__
            // Leave the guard outside automatic destruction so pthread_exit
            // exercises the Darwin owner-exit hook even on unwinding runtimes.
            alignas(NamedMutex::Guard) std::byte bytes[sizeof(NamedMutex::Guard)];
            ::new (bytes) NamedMutex::Guard(static_cast<NamedMutex*>(argument)->lock());
            pthread_exit(nullptr);
#else
            auto guard = static_cast<NamedMutex*>(argument)->lock();
            if (guard.status() != Acquisition::normal)
                return {};
#ifdef _WIN32
            ExitThread(0);
#else
            // pthread_exit would unwind C++ guards. Exit this thread only.
            syscall(SYS_exit, 0);
            std::abort();
#endif
#endif
        }

        TEST_F(NamedMutexTest, OwnerThreadExitsWhileProcessLives)
        {
            NamedMutex mutex(name);
#ifdef _WIN32
            HANDLE thread = CreateThread(nullptr, 0, abandon_thread, &mutex, 0, nullptr);
            ASSERT_NE(thread, nullptr);
            ASSERT_EQ(WaitForSingleObject(thread, INFINITE), WAIT_OBJECT_0);
            CloseHandle(thread);
#else
            pthread_t thread;
            ASSERT_EQ(pthread_create(&thread, nullptr, abandon_thread, &mutex), 0);
            ASSERT_EQ(pthread_join(thread, nullptr), 0);
#endif
            {
                auto guard = mutex.lock();
                ASSERT_EQ(guard.status(), Acquisition::abandoned);
                guard.complete_recovery();
            }
            EXPECT_EQ(Child("normal", name).wait(), 0);
        }

    } // namespace

    void detail::interrupt_mutex_initialization()
    {
        if (interrupt_initialization)
            die(died);
    }

} // namespace logweaver::impl

int storage_child(const std::string& action, const std::string& name);

int main(int argc, char** argv)
{
    if (argc == 4 && std::string_view(argv[1]) == "--child" && std::string_view(argv[2]).starts_with("storage"))
        return storage_child(argv[2], argv[3]);
    if (argc == 4 && std::string_view(argv[1]) == "--child")
        return logweaver::impl::child_main(argv[2], argv[3]);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
