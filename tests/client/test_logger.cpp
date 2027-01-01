// File: tests/client/test_logger.cpp
// SPDX-License-Identifier: Apache-2.0
#include <logweaver/logger.hpp>
#include <gtest/gtest.h>

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "../platform/process.hpp"
#include "../ringbuffer/storage_fixture.hpp"
#include "../../src/platform/clock.hpp"
#include "../../src/platform/process.hpp"
#include "../../src/storage/storage.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <new>
#include <string>
#include <thread>
#include <vector>

extern "C" int severity_codes_match_from_c(void);
extern "C" logweaver_status_t write_from_c(void);

#ifdef LOGWEAVER_WRAP_ATFORK
using ForkHandler = void (*)();
static bool reject_registration{};
extern "C" int __real_pthread_atfork(ForkHandler, ForkHandler, ForkHandler);
extern "C" int __wrap_pthread_atfork(ForkHandler prepare, ForkHandler parent, ForkHandler child)
{
    if (reject_registration)
        return ENOMEM;
    return __real_pthread_atfork(prepare, parent, child);
}
#endif

#ifndef LOGWEAVER_SHARED
// Count C++ allocations only during the calls under test, excluding GoogleTest.
static thread_local std::size_t* allocations{};
static thread_local bool fail_next_allocation{};

void* operator new(std::size_t size)
{
    if (fail_next_allocation) {
        fail_next_allocation = false;
        throw std::bad_alloc{};
    }
    if (allocations)
        ++*allocations;
    if (auto ptr = std::malloc(size ? size : 1))
        return ptr;
    throw std::bad_alloc{};
}

void* operator new[](std::size_t size) { return ::operator new(size); }
// GoogleTest also uses nothrow allocation. Keep it paired with the same
// malloc/free replacements even when the compiler runtime intercepts new.
void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
    try {
        return ::operator new(size);
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t size, const std::nothrow_t& tag) noexcept { return ::operator new(size, tag); }
void operator delete(void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }
void operator delete[](void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }
#endif


namespace logweaver {

    namespace {

        namespace fs = std::filesystem;
        using impl::Storage;
        using namespace std::string_view_literals;

        static_assert(std::is_same_v<Severity, impl::Severity>);
        static_assert(noexcept(initialize()));
        static_assert(noexcept(write(Severity::info, {}, {})));
        static_assert(sizeof(logweaver_severity_t) == 1 && sizeof(logweaver_status_t) == 4);

        // Each scenario needs a fresh process. The parent owns the temporary
        // directory and can inspect it after the child's static destructors run.
        const char* child_name{};

        struct ExitLog {
            ~ExitLog()
            {
                write(Severity::info, "exit", "static destructor");
            }
        };

        class LoggerTest : public ::testing::Test {
        protected:
            const std::string name = child_name ? child_name :
                "LogWeaverClient" + std::to_string(impl::platform::new_uuid().low);
            const fs::path directory = fs::temp_directory_path() / name;
            const fs::path config = directory / "logweaver.conf";
            const fs::path file = directory / "events.lw";
            bool created{};

            void run_child()
            {
                const auto test = ::testing::UnitTest::GetInstance()->current_test_info();
                ASSERT_EQ(impl::test::Child(test->name(), name).wait(), 0);
            }

            void SetUp() override
            {
                if (child_name) {
#ifdef _WIN32
                    ASSERT_TRUE(SetEnvironmentVariableW(L"LOGWEAVER_HOME", directory.c_str()));
#else
                    ASSERT_EQ(setenv("LOGWEAVER_HOME", directory.c_str(), 1), 0);
#endif
                    return;
                }
                created = fs::create_directory(directory);
                ASSERT_TRUE(created);
                ASSERT_TRUE(std::ofstream(config) <<
                            "[buffers]\n0=4K\n1=256K\n2=8K\n[routing]\nsystem=0\n"
                            "fatal=0\ncritical=0\nerror=0\nwarning=2\ninfo=1\ndebug=1\ntrace=1\n");
            }

            void TearDown() override
            {
                if (created)
                    fs::remove_all(directory);
            }
        };

        TEST_F(LoggerTest, EarlierStaticCanLogAfterMainReturns)
        {
            if (child_name) {
                // Construct this object first so it is destroyed after any
                // ordinary function-local static initialized by the write.
                static ExitLog report;
                ASSERT_EQ(write(Severity::info, "main", "before exit"), Status::ok);
                return;
            }

            ASSERT_NO_FATAL_FAILURE(run_child());
            Storage data(file);
            auto access = data.lock();
            ASSERT_EQ(access->validate(), impl::RingError::none);
            ASSERT_EQ(access->counter(), 2u);
            const auto reader = access->buffer(1);
            ASSERT_TRUE(reader);
            ASSERT_TRUE(reader->first());
            ASSERT_TRUE(reader->last());
            EXPECT_EQ(reader->first()->record.message(), "before exit");
            EXPECT_EQ(reader->last()->record.tag(), "exit");
            EXPECT_EQ(reader->last()->record.message(), "static destructor");
        }

        TEST_F(LoggerTest, FirstWriteCanOccurInStaticDestructor)
        {
            if (child_name) {
                static ExitLog report;
                return;
            }

            ASSERT_NO_FATAL_FAILURE(run_child());
            Storage data(file);
            auto access = data.lock();
            ASSERT_EQ(access->counter(), 1u);
            const auto first = access->buffer(1)->first();
            ASSERT_TRUE(first);
            EXPECT_EQ(first->record.message(), "static destructor");
        }

        TEST_F(LoggerTest, ApplicationsCanWriteTraceThroughFatal)
        {
            if (!child_name)
                return run_child();

            EXPECT_TRUE(severity_codes_match_from_c());
            for (const auto level : {Severity::trace, Severity::debug, Severity::info, Severity::warning,
                                     Severity::error, Severity::critical, Severity::fatal})
                ASSERT_EQ(write(level, "levels", "synthetic"), Status::ok);
            EXPECT_EQ(write(Severity::system, {}, {}), Status::invalid_argument);
            EXPECT_EQ(logweaver_write(8, nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0),
                      LOGWEAVER_INVALID_ARGUMENT);
            Storage data(file);
            EXPECT_EQ(data.lock()->counter(), 7u);
        }

        TEST_F(LoggerTest, LazyWriteAndCClientShareRoutesAndBinaryData)
        {
            if (!child_name)
                return run_child();

            std::array payload{std::byte{0}, std::byte{1}, std::byte{0xff}, std::byte{0}};
            const auto original = payload;
            ASSERT_EQ(write(Severity::debug, "a\\b", "msg\0tail"sv, {"raw\0bin"sv, payload}), Status::ok);
            payload.fill(std::byte{42});
            ASSERT_EQ(logweaver_initialize(), LOGWEAVER_OK);
            ASSERT_EQ(write_from_c(), LOGWEAVER_OK);
            ASSERT_EQ(logweaver_write(LOGWEAVER_SEVERITY_FATAL, nullptr, 0, nullptr, 0,
                                      nullptr, 0, nullptr, 0), LOGWEAVER_OK);

            Storage data(file);
            auto access = data.lock();
            ASSERT_EQ(access->validate(), impl::RingError::none);
            ASSERT_EQ(access->counter(), 3u);
            const auto first = access->buffer(1)->first();
            ASSERT_TRUE(first);
            EXPECT_EQ(first->record.counter(), 1u);
            EXPECT_EQ(first->record.severity(), Severity::debug);
            EXPECT_EQ(first->record.tag(), "a\\b");
            EXPECT_EQ(first->record.message(), "msg\0tail"sv);
            EXPECT_EQ(first->record.format(), "raw\0bin"sv);
            EXPECT_TRUE(std::ranges::equal(first->record.blob(), original));
            const auto second = access->buffer(2)->first();
            ASSERT_TRUE(second);
            EXPECT_EQ(second->record.counter(), 2u);
            EXPECT_EQ(second->record.severity(), Severity::warning);
            EXPECT_EQ(second->record.tag(), "c\0tag"sv);
            EXPECT_EQ(second->record.message(), "hello\0world"sv);
            EXPECT_EQ(second->record.format(), "bytes");
            EXPECT_TRUE(std::ranges::equal(second->record.blob(),
                        std::array{std::byte{0}, std::byte{0xff}, std::byte{1}, std::byte{0}}));
            const auto third = access->buffer(0)->first();
            ASSERT_TRUE(third);
            EXPECT_EQ(third->record.counter(), 3u);
            EXPECT_TRUE(third->record.blob().empty());
            EXPECT_TRUE(third->record.message().empty());
        }

        TEST_F(LoggerTest, UsesNativeProcessThreadAndUpdatedStorageClock)
        {
            if (!child_name)
                return run_child();

            const auto process = impl::platform::process_info();
            ASSERT_EQ(initialize(), Status::ok);
            Storage data(file);
            std::uint64_t base{};
            {
                auto access = data.lock();
                auto clock = access->metadata()->clock;
                base = ++clock.time_base;
                ASSERT_EQ(access->update_clock(clock), impl::RingError::none);
            }
            const auto start = impl::platform::monotonic_ns();
            ASSERT_EQ(write(Severity::info, "tag", "details"), Status::ok);
            const auto finish = impl::platform::monotonic_ns();
            auto access = data.lock();
            const auto first = access->buffer(1)->first();
            ASSERT_TRUE(first);
            const auto record = first->record;
            EXPECT_EQ(record.pid(), process.pid);
            EXPECT_EQ(record.tid(), impl::platform::thread_id());
            EXPECT_NE(record.tid(), 0u);
            EXPECT_EQ(record.hostname(), process.hostname);
            EXPECT_FALSE(record.hostname().empty());
            EXPECT_EQ(record.process(), process.name);
            EXPECT_FALSE(record.process().empty());
            EXPECT_EQ(record.time_base(), base);
            EXPECT_GE(record.monotonic_ns(), start);
            EXPECT_LE(record.monotonic_ns(), finish);
        }

        TEST_F(LoggerTest, RejectInvalidArgumentsBeforeLazyInitialization)
        {
            if (!child_name)
                return run_child();

            EXPECT_EQ(write(Severity::system, {}, {}), Status::invalid_argument);
            EXPECT_EQ(write(static_cast<Severity>(255), {}, {}), Status::invalid_argument);
            for (int i = 0; i < 4; ++i)
                EXPECT_EQ(logweaver_write(LOGWEAVER_SEVERITY_INFO, nullptr, i == 0, nullptr, i == 1,
                                          nullptr, i == 2, nullptr, i == 3), LOGWEAVER_INVALID_ARGUMENT);
            const auto huge = std::numeric_limits<std::size_t>::max();
            EXPECT_EQ(logweaver_write(LOGWEAVER_SEVERITY_INFO, "x", huge, nullptr, 0, nullptr, 0,
                                      nullptr, 0), LOGWEAVER_RECORD_TOO_LARGE);
            EXPECT_EQ(write(Severity::info, {}, {}, {std::string(65536, 'f'), {}}), Status::record_too_large);
            EXPECT_FALSE(fs::exists(file));
            EXPECT_EQ(write(Severity::error, {}, std::string(4096, 'x')), Status::record_too_large);
            ASSERT_EQ(write(Severity::info, {}, {}), Status::ok);
            EXPECT_EQ(Storage(file).lock()->counter(), 1u);
        }

        TEST_F(LoggerTest, InitializationFailureIsRetryableAndSuccessIsIdempotent)
        {
            if (!child_name)
                return run_child();

            ASSERT_TRUE(std::ofstream(config) << "invalid");
            EXPECT_EQ(initialize(), Status::configuration_error);
            EXPECT_EQ(write(Severity::info, {}, {}), Status::configuration_error);
            EXPECT_FALSE(fs::exists(file));
            ASSERT_TRUE(std::ofstream(config) << "[buffers]\n0=4K\n[routing]\n"
                        "system=0\nfatal=0\ncritical=0\nerror=0\nwarning=0\ninfo=0\ndebug=0\ntrace=0\n");
            ASSERT_EQ(logweaver_initialize(), LOGWEAVER_OK);
            ASSERT_EQ(initialize(), Status::ok);
            ASSERT_TRUE(std::ofstream(config) << "ignored");
            ASSERT_EQ(write(Severity::trace, {}, "initialized"), Status::ok);
            EXPECT_EQ(Storage(file).lock()->counter(), 1u);
        }

        TEST_F(LoggerTest, DamagedStorageReturnsErrorWithoutReformat)
        {
            if (!child_name)
                return run_child();

            ASSERT_TRUE(std::ofstream(file));
            EXPECT_EQ(initialize(), Status::storage_error);
            EXPECT_EQ(fs::file_size(file), 0u);
            ASSERT_TRUE(std::ofstream(file) << "damaged");
            EXPECT_EQ(initialize(), Status::storage_error);
            EXPECT_EQ(write(Severity::warning, {}, {}), Status::storage_error);
            EXPECT_EQ(fs::file_size(file), 7u);
        }

        TEST_F(LoggerTest, InterruptedTailLinkDefersRepairToNextPublicWrite)
        {
            if (!child_name)
                return run_child();

            for (auto message : {"one", "two", "three"})
                ASSERT_EQ(write(Severity::info, {}, message), Status::ok);
            Storage data(file);
            impl::MappedFile mapping;
            ASSERT_TRUE(mapping.open(file));
            std::vector<std::byte> interrupted;
            {
                auto access = data.lock();
                const auto tail = access->buffer(1)->last();
                ASSERT_TRUE(tail);
                constexpr std::array<std::uint64_t, 3> sizes{4096, 256 * 1024, 8192};
                auto bytes = impl::fixture::records(impl::fixture::ring(mapping.bytes(), sizes, 1));
                using Header = impl::RecordHeader;
                bytes[tail->offset + Header::Layout::offset<&Header::next_inv>()] ^= std::byte{1};
                ASSERT_EQ(access->validate(), impl::RingError::corrupted_link);
                interrupted.assign(mapping.bytes().begin(), mapping.bytes().end());
            }
            EXPECT_EQ(write(Severity::info, {}, "declined"), Status::storage_error);
            {
                // Observe the marker without running Storage::lock's repair.
                // The abandoned guard passes it on unchanged at destruction.
                impl::NamedMutex marker(impl::NamedMutex::File{directory / "events.lw.lw-lock"});
                auto guard = marker.lock();
                ASSERT_EQ(guard.status(), impl::NamedMutex::Acquisition::abandoned);
                EXPECT_TRUE(std::ranges::equal(mapping.bytes(), interrupted));
            }
            testing::internal::CaptureStdout();
            testing::internal::CaptureStderr();
            const auto result = write(Severity::info, {}, "after");
            EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
            EXPECT_EQ(testing::internal::GetCapturedStdout(), "");
            ASSERT_EQ(result, Status::ok);
            auto access = data.lock();
            EXPECT_FALSE(access.was_abandoned());
            ASSERT_EQ(access->validate(), impl::RingError::none);
            EXPECT_EQ(access->counter(), 5u);
            ASSERT_EQ(access->buffer(0)->count(), 1u);
            const auto diagnostic = access->buffer(0)->last()->record;
            EXPECT_EQ(diagnostic.severity(), Severity::system);
            EXPECT_EQ(diagnostic.counter(), 4u);
            EXPECT_TRUE(diagnostic.message().starts_with("storage repaired reason=record link"));
            const auto ring = access->buffer(1);
            ASSERT_EQ(ring->count(), 4u);
            auto it = ring->begin();
            constexpr std::array<unsigned, 4> counters{1, 2, 3, 5};
            std::size_t index{};
            for (auto message : {"one", "two", "three", "after"}) {
                const auto record = *it++;
                EXPECT_EQ(record.message(), message);
                EXPECT_EQ(record.counter(), counters[index++]);
            }
        }

        TEST_F(LoggerTest, FailedWriteRequestsRecoveryForNextCaller)
        {
            if (!child_name)
                return run_child();

            ASSERT_EQ(write(Severity::info, {}, "before"), Status::ok);
            Storage data(file);
            {
                auto access = data.lock();
                impl::MappedFile mapping;
                ASSERT_TRUE(mapping.open(file));
                mapping.bytes().front() ^= std::byte{1};
            }
            EXPECT_EQ(write(Severity::info, {}, "broken"), Status::storage_error);
            ASSERT_EQ(write(Severity::info, {}, "after"), Status::ok);
            auto access = data.lock();
            EXPECT_EQ(access->validate(), impl::RingError::none);
            EXPECT_EQ(access->counter(), 3u);
            const auto diagnostic = access->buffer(0)->last();
            ASSERT_TRUE(diagnostic);
            EXPECT_EQ(diagnostic->record.severity(), Severity::system);
            EXPECT_EQ(diagnostic->record.counter(), 2u);
            EXPECT_TRUE(diagnostic->record.message().starts_with("storage repaired"));
            EXPECT_EQ(access->buffer(1)->count(), 2u);
        }

#ifndef _WIN32
        bool exited_successfully(pid_t child)
        {
            int status{};
            pid_t result;
            do {
                result = waitpid(child, &status, 0);
            } while (result < 0 && errno == EINTR);
            return result == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        }

        TEST_F(LoggerTest, RepeatedAndNestedForksRetainStorageAndRefreshOnlyChildPid)
        {
            if (!child_name)
                return run_child();

            ASSERT_EQ(initialize(), Status::ok);
            const auto parent = static_cast<std::uint64_t>(getpid());
            Storage observer(file);
            const auto identity = observer.lock()->metadata()->storage_uuid;
            ASSERT_EQ(write(Severity::info, "parent", "start"), Status::ok);

            // An attempt to resolve and open default storage again would fail.
            ASSERT_EQ(setenv("LOGWEAVER_HOME", file.c_str(), 1), 0);
            std::array<pid_t, 2> children{};
            for (auto& child : children) {
                child = fork();
                if (child == 0) {
                    if (write(Severity::info, "child", "before") != Status::ok)
                        _exit(1);
                    const auto nested = fork();
                    if (nested == 0)
                        _exit(write(Severity::warning, "grandchild", "nested") == Status::ok ? 0 : 2);
                    if (nested < 0 || !exited_successfully(nested))
                        _exit(3);
                    // Report the actual grandchild PID returned by fork().
                    _exit(write(Severity::info, "child", std::to_string(nested)) == Status::ok ? 0 : 4);
                }
                ASSERT_GT(child, 0);
                ASSERT_TRUE(exited_successfully(child));
                ASSERT_EQ(write(Severity::info, "parent", "after"), Status::ok);
            }

            auto access = observer.lock();
            ASSERT_EQ(access->validate(), impl::RingError::none);
            EXPECT_EQ(access->metadata()->storage_uuid, identity);
            ASSERT_EQ(access->counter(), 9u);
            const auto info = access->buffer(1);
            const auto warnings = access->buffer(2);
            ASSERT_TRUE(info && warnings);
            ASSERT_EQ(info->count(), 7u);
            ASSERT_EQ(warnings->count(), 2u);
            auto event = info->begin();
            auto nested = warnings->begin();
            std::uint64_t counter = 1;
            const auto first = *event++;
            EXPECT_EQ(first.pid(), parent);
            EXPECT_EQ(first.counter(), counter++);
            for (const auto child : children) {
                const auto before = *event++;
                const auto grandchild = *nested++;
                const auto after = *event++;
                const auto resumed = *event++;
                EXPECT_EQ(before.counter(), counter++);
                EXPECT_EQ(grandchild.counter(), counter++);
                EXPECT_EQ(after.counter(), counter++);
                EXPECT_EQ(resumed.counter(), counter++);
                EXPECT_EQ(before.pid(), static_cast<std::uint64_t>(child));
                EXPECT_NE(grandchild.pid(), parent);
                EXPECT_NE(grandchild.pid(), before.pid());
                EXPECT_EQ(std::to_string(grandchild.pid()), after.message());
                EXPECT_EQ(after.pid(), before.pid());
                EXPECT_EQ(resumed.pid(), parent);
            }
        }

        TEST_F(LoggerTest, PreforkWorkersAndParentShareOneCounter)
        {
            if (!child_name)
                return run_child();

            // Initialize lazily, then let all processes write without exec.
            ASSERT_EQ(write(Severity::info, "parent", "start"), Status::ok);
            constexpr std::size_t count = 100;
            const auto emit = [] {
                for (std::size_t i = 0; i < count; ++i)
                    if (logweaver_write(LOGWEAVER_SEVERITY_INFO, "worker", 6, "event", 5,
                                        nullptr, 0, nullptr, 0) != LOGWEAVER_OK)
                        return false;
                return true;
            };
            std::array<pid_t, 3> pids{getpid()};
            for (std::size_t i = 1; i < pids.size(); ++i) {
                pids[i] = fork();
                if (!pids[i])
                    _exit(emit() ? 0 : 1);
                ASSERT_GT(pids[i], 0);
            }
            EXPECT_TRUE(emit());
            for (std::size_t i = 1; i < pids.size(); ++i)
                EXPECT_TRUE(exited_successfully(pids[i]));

            Storage data(file);
            auto access = data.lock();
            ASSERT_EQ(access->validate(), impl::RingError::none);
            ASSERT_EQ(access->counter(), 1 + count * pids.size());
            const auto reader = access->buffer(1);
            ASSERT_TRUE(reader);
            std::array<std::size_t, 3> records{};
            std::uint64_t counter{};
            for (const auto& record : *reader) {
                EXPECT_EQ(record.counter(), ++counter);
                const auto it = std::ranges::find(pids, record.pid());
                ASSERT_NE(it, pids.end());
                ++records[it - pids.begin()];
            }
            EXPECT_EQ(records[0], count + 1);
            EXPECT_EQ(records[1], count);
            EXPECT_EQ(records[2], count);
        }

#ifdef LOGWEAVER_WRAP_ATFORK
        TEST_F(LoggerTest, ForkRegistrationFailureAllowsRetry)
        {
            if (!child_name)
                return run_child();

            reject_registration = true;
            EXPECT_EQ(initialize(), Status::platform_error);
            EXPECT_EQ(write(Severity::info, {}, "failed"), Status::platform_error);
            reject_registration = false;
            ASSERT_EQ(initialize(), Status::ok);
            reject_registration = true;
            ASSERT_EQ(initialize(), Status::ok);
            const auto child = fork();
            if (!child)
                _exit(write(Severity::info, {}, "retry") == Status::ok ? 0 : 1);
            ASSERT_GT(child, 0);
            ASSERT_TRUE(exited_successfully(child));
            Storage data(file);
            auto access = data.lock();
            ASSERT_EQ(access->counter(), 1u);
            const auto first = access->buffer(1)->first();
            ASSERT_TRUE(first);
            EXPECT_EQ(first->record.pid(), static_cast<std::uint64_t>(child));
        }
#endif
#endif

        TEST_F(LoggerTest, ConcurrentFirstInitializationAndWrites)
        {
            if (!child_name)
                return run_child();

            constexpr std::size_t writers = 6;
            constexpr std::size_t count = 80;
            std::barrier start(writers + 1);
            std::atomic<unsigned> failures{};
            std::array<std::uint64_t, writers> ids{};
            std::array<std::thread, writers> threads;
            for (std::size_t i = 0; i < writers; ++i) {
                threads[i] = std::thread([&, i] {
                    ids[i] = impl::platform::thread_id();
                    start.arrive_and_wait();
                    if (i % 2 && initialize() != Status::ok)
                        ++failures;
                    for (std::size_t j = 0; j < count; ++j)
                        if (write(Severity::info, "thread", "event") != Status::ok)
                            ++failures;
                });
            }
            start.arrive_and_wait();
            for (int i = 0; i < 20; ++i) {
                if (logweaver_initialize() != LOGWEAVER_OK)
                    ++failures;
                std::this_thread::yield();
            }
            for (auto& worker : threads)
                worker.join();
            ASSERT_EQ(failures.load(), 0u);
            Storage data(file);
            auto access = data.lock();
            ASSERT_EQ(access->validate(), impl::RingError::none);
            ASSERT_EQ(access->counter(), writers * count);
            std::array<std::size_t, writers> seen{};
            std::uint64_t counter{};
            const auto reader = access->buffer(1);
            ASSERT_TRUE(reader);
            for (const auto& record : *reader) {
                EXPECT_EQ(record.counter(), ++counter);
                EXPECT_TRUE(impl::platform::valid_offset(record.utc_offset_minutes()) ||
                            record.utc_offset_minutes() == impl::platform::unknown_offset);
                const auto it = std::ranges::find(ids, record.tid());
                ASSERT_NE(it, ids.end());
                ++seen[it - ids.begin()];
            }
            for (auto n : seen)
                EXPECT_EQ(n, count);
        }

#ifndef LOGWEAVER_SHARED
        TEST_F(LoggerTest, MissingRepairDetailAllocationPreservesSuccessfulWrite)
        {
            if (!child_name)
                return run_child();

            ASSERT_EQ(write(Severity::info, {}, "before"), Status::ok);
            Storage data(file);
            {
                auto access = data.lock();
                impl::MappedFile mapping;
                ASSERT_TRUE(mapping.open(file));
                mapping.bytes().front() ^= std::byte{1};
                access.require_recovery();
            }
            testing::internal::CaptureStdout();
            testing::internal::CaptureStderr();
            fail_next_allocation = true;
            const auto result = write(Severity::info, {}, "after");
            const bool consumed = !fail_next_allocation;
            fail_next_allocation = false;
            EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
            EXPECT_EQ(testing::internal::GetCapturedStdout(), "");
            EXPECT_TRUE(consumed);
            ASSERT_EQ(result, Status::ok);
            auto access = data.lock();
            EXPECT_FALSE(access.was_abandoned());
            ASSERT_EQ(access->validate(), impl::RingError::none);
            EXPECT_EQ(access->buffer(1)->first()->record.message(), "before");
            EXPECT_EQ(access->buffer(1)->last()->record.message(), "after");
            ASSERT_EQ(access->buffer(0)->count(), 1u);
            EXPECT_TRUE(access->buffer(0)->last()->record.message().starts_with("storage repaired"));
            EXPECT_EQ(access->counter(), 3u);
        }

        TEST_F(LoggerTest, AllocationFailureDuringFirstWriteCanBeRetried)
        {
            if (!child_name)
                return run_child();

            fail_next_allocation = true;
            const auto status = write(Severity::info, "first", "not stored");
            fail_next_allocation = false;
            EXPECT_EQ(status, Status::out_of_memory);
            EXPECT_FALSE(fs::exists(file));
            ASSERT_EQ(write(Severity::info, "retry", "stored"), Status::ok);
            EXPECT_EQ(Storage(file).lock()->counter(), 1u);
        }

        TEST_F(LoggerTest, InitializedWritesDoNotAllocate)
        {
            if (!child_name)
                return run_child();

            ASSERT_EQ(initialize(), Status::ok);
            const std::array<std::byte, 256> bytes{};
            std::size_t calls{};
            bool ok = true;
            allocations = &calls;
            for (int i = 0; i < 128; ++i) {
                if (initialize() != Status::ok ||
                    write(Severity::error, "test", "wrapped", {"binary", bytes}) != Status::ok)
                    ok = false;
            }
            allocations = nullptr;
            EXPECT_TRUE(ok);
            EXPECT_EQ(calls, 0u);
        }
#endif

    } // namespace
} // namespace logweaver

int main(int argc, char** argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    if (argc == 4 && std::string_view{argv[1]} == "--child") {
        logweaver::child_name = argv[3];
        GTEST_FLAG_SET(filter, std::string("LoggerTest.") + argv[2]);
    }
    return RUN_ALL_TESTS();
}
