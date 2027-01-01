// File: tests/storage/test_storage.cpp
// SPDX-License-Identifier: Apache-2.0
#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "../platform/process.hpp"
#include "../ringbuffer/storage_fixture.hpp"
#include "../../src/platform/storageextent.hpp"
#include "../../src/storage/storage.hpp"
#include "../../src/platform/paths.hpp"
#include "../../src/platform/process.hpp"
#include "../../src/ringbuffer/storageformat.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <barrier>
#include <chrono>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#ifdef __linux__
#include <grp.h>
#include <sys/stat.h>
#endif


namespace logweaver::impl {

    namespace {

        namespace fs = std::filesystem;
        using test::Child;
        constexpr auto length = RecordHeader::serialized_size;
        constexpr std::array<std::uint64_t, 2> sizes{
            RingHeader::serialized_size + 256 * length, RingHeader::serialized_size + 4 * length
        };
        constexpr int interrupted = 73;
        constexpr int missing = 26;
        constexpr int invalid_config = 27;
        constexpr auto configured =
            "[buffers]\n0=4K\n1=8K\n"
            "[routing]\nsystem=0\nfatal=0\ncritical=0\nerror=0\nwarning=1\ninfo=1\ndebug=1\ntrace=1\n";
        constexpr SeverityMapping configured_routes{1, 1, 1, 1, 0, 0, 0, 0};

        thread_local std::int16_t simulated_minutes = 345;
        thread_local int calendar_samples{};
        std::int16_t calendar_sample(std::int64_t) noexcept
        {
            ++calendar_samples;
            return simulated_minutes;
        }

        std::string_view interrupt_at;
        std::size_t recovery_attempts{};
        std::byte* interrupt_store{};

        struct TouchTrace {
            std::array<unsigned, 16> values{};
            std::size_t count{};
            std::size_t at_lock{};

            bool matches(std::initializer_list<unsigned> expected) const
            {
                return count == expected.size() && count <= values.size() &&
                       std::equal(expected.begin(), expected.end(), values.begin());
            }
        };

        thread_local TouchTrace touches;

        fs::path root(const std::string& name)
        {
            return fs::temp_directory_path() / name;
        }

        void damage(const fs::path& path)
        {
            MappedFile file;
            if (!file.open(path))
                test::die(11);
            // Destroy one complete metadata replica and the first ring state.
            std::fill_n(file.bytes().begin(), storage::data_offset(sizes.size()) +
                        RingState::serialized_size, std::byte{0xBE});
        }

        // Only change the environment and working directory of a private child.
        void set_paths(const fs::path& home, const char* portable)
        {
#ifdef _WIN32
            if (!SetEnvironmentVariableW(L"LOGWEAVER_HOME", home.c_str()) ||
                !SetEnvironmentVariableA("LOGWEAVER_PORTABLE", portable))
                throw std::system_error(GetLastError(), std::system_category());
#else
            if (setenv("LOGWEAVER_HOME", home.c_str(), 1) || setenv("LOGWEAVER_PORTABLE", portable, 1))
                throw std::system_error(errno, std::system_category());
#endif
        }

        int check_paths(const std::string& action, const fs::path& directory)
        {
            fs::current_path(directory / "work");
            if (action == "storagePathsSystem") {
                const auto system = platform::system_paths();
                for (auto value : {"", "0", "01", "true", "1 "}) {
                    set_paths({}, value);
                    const auto paths = platform::resolve_paths();
                    if (paths.config_dir != system.config_dir || paths.data_dir != system.data_dir ||
                        !paths.config_dir.is_absolute() || !paths.data_dir.is_absolute())
                        return 20;
                }
                return 0;
            }

            const bool use_home = action == "storagePathsHome";
            const auto home = directory / u8"custom \u03bb home";
            set_paths(use_home ? home : fs::path{}, "1");
            if (action == "storagePathsBlocked") {
                try {
                    static_cast<void>(platform::resolve_paths());
                } catch (const fs::filesystem_error&) {
                    return 0;
                }
                return 21;
            }

            const auto expected = use_home ? home : directory / "app folder" / "logweaver";
            const auto paths = platform::resolve_paths();
            if (!fs::is_directory(expected) || !fs::equivalent(paths.config_dir, expected) ||
                !fs::equivalent(paths.data_dir, expected))
                return 22;
            if (!(std::ofstream(paths.config_dir / "logweaver.conf") << configured))
                return 23;
            {
                auto data = use_home ? Storage::open_default(sizes) : Storage::open_default();
                auto access = data.lock();
                if (access->severity_mapping() != (use_home ? SeverityMapping{} : configured_routes))
                    return 28;
                if (!access->write({.message = "portable"}))
                    return 24;
            }
            auto reopened = Storage::open_default();
            return reopened.lock()->counter() == 1 ? 0 : 25;
        }

        int run_child(const std::string& action, const std::string& name)
        {
            if (action == "storageExplicit" || action == "storageLazy") {
                set_paths(root(name), "0");
                calendar_samples = 0;
                if (action == "storageExplicit" && logweaver::initialize() != Status::ok)
                    return 41;
                if (action == "storageExplicit" && !calendar_samples)
                    return 42;
                if (logweaver::write(Severity::info, "init", "first") != Status::ok || !calendar_samples)
                    return 43;
                auto data = Storage::open_existing();
                const auto calls = calendar_samples;
                {
                    auto access = data.lock();
                    const auto record = access->buffer(1)->last()->record;
                    if (record.utc_offset_minutes() != 345)
                        return 44;
                    // A synthetic expired window represents long inactivity.
                    access->publish_offsets({{1,10},{-60},1});
                }
                for (int i = 0; i < 5; ++i)
                    if (logweaver::write(Severity::info,"idle","late") != Status::ok)
                        return 45;
                const auto guard = data.lock();
                return calendar_samples == calls &&
                       guard->buffer(1)->last()->record.utc_offset_minutes() == platform::unknown_offset ? 0 : 46;
            }
            if (action == "storageTouch") {
                set_paths(root(name), "0");
                if (logweaver::initialize() != Status::ok)
                    return 30;
                const auto page = platform::process_info().page_size;
                std::string message(page + 2, 'm');
                message[page] = 'M';
                message.back() = '!';
                std::vector<std::byte> payload(2 * page + 1, std::byte{1});
                payload[page] = std::byte{2};
                payload.back() = std::byte{3};

                touches = {};
                if (logweaver::write(Severity::info, "tag", message, {"fmt", payload}) != Status::ok)
                    return 31;
                if (touches.at_lock != touches.count ||
                    !touches.matches({'t', 'g', 'm', 'M', '!', 'f', 't', 1, 2, 3}))
                    return 32;
                return 0;
            }
            if (action.starts_with("storagePaths"))
                return check_paths(action, root(name));
            if (action.starts_with("storageConfig")) {
                set_paths(root(name), "0");
                try {
                    auto data = action == "storageConfigExisting" ?
                        Storage::open_existing() : Storage::open_default();
                    return data.lock()->write({.message = "configured"}) ? 0 : 29;
                } catch (const std::invalid_argument&) {
                    return invalid_config;
                } catch (const std::system_error& error) {
                    if (error.code() == std::errc::no_such_file_or_directory)
                        return missing;
                    throw;
                }
            }
            const auto path = root(name) / "events";
#ifdef __linux__
            if (action == "storageUser") {
                if (setgroups(0, nullptr) || setgid(65534) || setuid(65534))
                    return 17;
                Storage peer(root(name) / "alias");
                auto access = peer.lock();
                if (!access->write(0, {.message = "peer"}))
                    return 18;
                access.require_recovery();
                return 0;
            }
#endif
            if (action == "storageCreate")
                interrupt_at = "creating";
            if (action == "storagePublish")
                interrupt_at = "publishing";
            if (action == "storageRecover")
                interrupt_at = "recovering";
            if (action == "storageTornWrite")
                interrupt_at = "locked";
            if (action.starts_with("storageRace")) {
                fs::create_directory(root(name) / action.substr(11));
                for (int i = 0; i < 4; ++i)
                    while (!fs::exists(root(name) / std::to_string(i)))
                        std::this_thread::yield();
                simulated_minutes = static_cast<std::int16_t>(100 + action.back() - '0');
                Storage data(path, sizes);
                const auto selected = data.lock()->offsets();
                if (!selected.valid() || selected.minutes[0] < 100 || selected.minutes[0] > 103)
                    return 47;
                for (int i = 0; i < 50; ++i)
                    if (!data.lock()->write(0, {.pid = static_cast<std::uint64_t>(action.back() - '0')}))
                        return 12;
                return 0;
            }
            Storage data(path, sizes);
            auto access = data.lock();
            if (action == "storageTornWrite") {
                static_cast<void>(access->write(0, {.message = "committing"}));
                return 19;
            }
            if (action == "storageDie") {
                if (!access->write(0, {.message = "survives"}))
                    return 13;
                damage(path);
                test::die(interrupted);
            }
            if (action == "storageWrite")
                return access->write(1, {.message = "other"}) ? 0 : 14;
            return 15;
        }

        class StorageTest : public ::testing::Test {
        protected:

            const std::string name = "LogWeaverStorage" + std::to_string(
                std::chrono::high_resolution_clock::now().time_since_epoch().count())
                + ::testing::UnitTest::GetInstance()->current_test_info()->name();
            const fs::path directory = root(name);
            const fs::path path = directory / "events";
            const fs::path data_file = directory / "events.lw";
            const fs::path config_file = directory / "logweaver.conf";
            bool created{};

            fs::path copy_application() const
            {
                const auto app = directory / "app folder" / "test.exe";
                fs::create_directory(app.parent_path());
                fs::create_directory(directory / "work");
                fs::copy_file(platform::executable_path(), app);
#ifdef _WIN32
                return app;
#else
                const auto alias = directory / "launcher";
                fs::create_symlink(app, alias);
                return alias;
#endif
            }

            auto staging_count() const
            {
                return std::ranges::count_if(fs::directory_iterator(directory), [](const auto& entry) {
                    return entry.path().filename().string().starts_with("events.lw-init-");
                });
            }

            void SetUp() override
            {
                created = fs::create_directory(directory);
                ASSERT_TRUE(created);
            }

            void TearDown() override
            {
                if (created)
                    fs::remove_all(directory);
            }
        };

    } // namespace

    TEST(TouchMemoryTest, EmptySingleByteAndExtremeStrides)
    {
        static_assert(noexcept(touch_memory({}, 1)));
        touches = {};
        touch_memory({}, 4096);
        touch_memory(as_blob("abc"), 0);
        EXPECT_TRUE(touches.matches({}));
        touch_memory(as_blob("x"), 4096);
        EXPECT_TRUE(touches.matches({'x'}));

        touches = {};
        touch_memory(as_blob("abc"), std::numeric_limits<std::size_t>::max());
        EXPECT_TRUE(touches.matches({'a', 'c'}));
        touches = {};
        touch_memory(as_blob("abc"), 1);
        EXPECT_TRUE(touches.matches({'a', 'b', 'c'}));
    }

    TEST(TouchMemoryTest, AlignedUnalignedAndMultiplePages)
    {
        constexpr std::size_t page = 16;
        alignas(page) std::array<std::byte, 4 * page> data{};
        for (std::size_t i = 0; i < data.size(); ++i)
            data[i] = static_cast<std::byte>(i);
        const auto original = data;
        const auto check = [&](Blob range, std::initializer_list<unsigned> expected) {
            touches = {};
            touch_memory(range, page);
            EXPECT_TRUE(touches.matches(expected));
        };
        const Blob bytes{data};
        check(bytes.first(page), {0, 15});
        check(bytes.first(page + 1), {0, 16});
        check(bytes.subspan(page - 1, 2), {15, 16});
        check(bytes.subspan(3, page), {3, 18});
        check(bytes, {0, 16, 32, 48, 63});
        check(bytes.subspan(5, 45), {5, 21, 37, 49});
        EXPECT_EQ(data, original);
    }

    TEST_F(StorageTest, LoggerTouchesAllCallerFieldsBeforeLocking)
    {
        const auto page = platform::process_info().page_size;
        ASSERT_GT(page, 3u);
        Storage data(data_file, std::array<std::uint64_t, 1>{4 * page + 4096});
        ASSERT_EQ(Child("storageTouch", name).wait(), 0);
        auto access = data.lock();
        EXPECT_EQ(access->validate(), RingError::none);
        EXPECT_EQ(access->counter(), 1u);
    }

    TEST_F(StorageTest, PortableFilesFollowExecutableAcrossWorkingDirectories)
    {
        const auto app = copy_application();
        const auto portable = directory / "app folder" / "logweaver";
        ASSERT_FALSE(fs::exists(portable));
        ASSERT_EQ(Child("storagePathsPortable", name, app).wait(), 0);
        EXPECT_TRUE(fs::is_regular_file(portable / "logweaver.conf"));
        EXPECT_TRUE(fs::is_regular_file(portable / "events.lw"));
        EXPECT_TRUE(fs::is_regular_file(portable / "events.lw.lw-lock"));
        EXPECT_TRUE(fs::is_empty(directory / "work"));
        EXPECT_FALSE(fs::exists(directory / "logweaver"));
    }

    TEST_F(StorageTest, HomeTakesPriorityOverPortable)
    {
        ASSERT_EQ(Child("storagePathsHome", name, copy_application()).wait(), 0);
        const auto home = directory / u8"custom \u03bb home";
        EXPECT_TRUE(fs::is_regular_file(home / "logweaver.conf"));
        EXPECT_TRUE(fs::is_regular_file(home / "events.lw"));
        EXPECT_FALSE(fs::exists(directory / "app folder" / "logweaver"));
    }

    TEST_F(StorageTest, OnlyExactPortableFlagOverridesSystemPaths)
    {
        ASSERT_EQ(Child("storagePathsSystem", name, copy_application()).wait(), 0);
        EXPECT_FALSE(fs::exists(directory / "app folder" / "logweaver"));
        EXPECT_TRUE(fs::is_empty(directory / "work"));
    }

    TEST_F(StorageTest, PortableDirectoryCollisionIsReported)
    {
        const auto app = copy_application();
        const auto file = directory / "app folder" / "logweaver";
        ASSERT_TRUE(std::ofstream(file) << "existing");
        ASSERT_EQ(Child("storagePathsBlocked", name, app).wait(), 0);
        EXPECT_EQ(fs::file_size(file), 8u);
        EXPECT_TRUE(fs::is_empty(directory / "work"));
    }

    TEST_F(StorageTest, MissingConfigUsesDefaultsOnlyWhenCreating)
    {
        ASSERT_EQ(Child("storageConfigExisting", name).wait(), missing);
        EXPECT_FALSE(fs::exists(data_file));
        ASSERT_EQ(Child("storageConfig", name).wait(), 0);
        EXPECT_FALSE(fs::exists(config_file));
        EXPECT_FALSE(fs::exists(path));
        ASSERT_EQ(Child("storageConfigExisting", name).wait(), 0);
        Storage data(data_file);
        auto access = data.lock();
        constexpr std::array mib{1u, 4u, 8u, 16u, 32u, 64u};
        ASSERT_EQ(access->size(), mib.size());
        for (std::size_t i = 0; i < mib.size(); ++i) {
            ASSERT_TRUE(access->buffer(i));
            EXPECT_EQ(access->buffer(i)->capacity() + RingHeader::serialized_size, mib[i] * 1024 * 1024);
            EXPECT_EQ(access->buffer(i)->count(), i == 4 ? 2u : 0u);
        }
        EXPECT_EQ(access->severity_mapping(), (SeverityMapping{5, 5, 4, 3, 2, 1, 1, 0}));
        EXPECT_EQ(access->counter(), 2u);
    }

    TEST_F(StorageTest, InvalidConfigNeverPublishesStorageAndCanBeCorrected)
    {
        ASSERT_TRUE(std::ofstream(config_file) << "[buffers]\n0=4K\n");
        EXPECT_EQ(Child("storageConfigExisting", name).wait(), missing);
        EXPECT_EQ(Child("storageConfig", name).wait(), invalid_config);
        EXPECT_FALSE(fs::exists(data_file));
        ASSERT_TRUE(fs::remove(config_file));
        ASSERT_TRUE(fs::create_directory(config_file));
        EXPECT_EQ(Child("storageConfig", name).wait(), invalid_config);
        EXPECT_FALSE(fs::exists(data_file));
        ASSERT_TRUE(fs::remove(config_file));
        ASSERT_TRUE(std::ofstream(config_file) << configured);
        ASSERT_EQ(Child("storageConfig", name).wait(), 0);
        Storage data(data_file);
        auto access = data.lock();
        EXPECT_FALSE(access.was_abandoned());
        EXPECT_EQ(access->severity_mapping(), configured_routes);
        EXPECT_EQ(access->buffer(1)->count(), 1u);
    }

    TEST_F(StorageTest, PublishedStorageOverridesChangedOrBrokenConfig)
    {
        ASSERT_TRUE(std::ofstream(config_file) << configured);
        ASSERT_EQ(Child("storageConfig", name).wait(), 0);
        Uuid id;
        {
            Storage original(data_file);
            id = original.lock()->metadata()->storage_uuid;
        }
        ASSERT_TRUE(std::ofstream(config_file) <<
                    "[buffers]\n0=32K\n[routing]\nsystem=0\nfatal=0\ncritical=0\nerror=0\n"
                    "warning=0\ninfo=0\ndebug=0\ntrace=0\n");
        ASSERT_EQ(Child("storageConfig", name).wait(), 0);
        ASSERT_TRUE(std::ofstream(config_file) << "bad data");
        ASSERT_EQ(Child("storageConfig", name).wait(), 0);
        ASSERT_TRUE(fs::remove(config_file));
        ASSERT_TRUE(fs::create_directory(config_file));
        damage(data_file);
        ASSERT_EQ(Child("storageConfig", name).wait(), 0);
        ASSERT_EQ(Child("storageConfigExisting", name).wait(), 0);
        Storage reopened(data_file);
        auto access = reopened.lock();
        EXPECT_EQ(access->metadata()->storage_uuid, id);
        ASSERT_EQ(access->size(), 2u);
        EXPECT_EQ(access->buffer(0)->capacity() + RingHeader::serialized_size, 4096u);
        EXPECT_EQ(access->buffer(1)->capacity() + RingHeader::serialized_size, 8192u);
        EXPECT_EQ(access->severity_mapping(), configured_routes);
        ASSERT_EQ(access->buffer(0)->count(), 1u);
        EXPECT_EQ(access->buffer(0)->first()->record.severity(), Severity::system);
        EXPECT_EQ(access->buffer(1)->count(), 5u);
        EXPECT_EQ(access->counter(), 6u);
        EXPECT_EQ(access->validate(), RingError::none);
    }

    TEST_F(StorageTest, DefaultOpenNeverReformatsDamagedExistingFile)
    {
        ASSERT_TRUE(std::ofstream(config_file) << configured);
        ASSERT_TRUE(std::ofstream(data_file) << "damaged");
        EXPECT_NE(Child("storageConfig", name).wait(), 0);
        std::ifstream input(data_file);
        std::string content;
        ASSERT_TRUE(input >> content);
        EXPECT_EQ(content, "damaged");
        EXPECT_EQ(fs::file_size(data_file), 7u);
    }

    TEST_F(StorageTest, CACHE_A_G_P_ExplicitInitializationWithoutDaemon)
    {
        ASSERT_TRUE(std::ofstream(config_file) << configured);
        EXPECT_EQ(Child("storageExplicit", name).wait(), 0);
    }

    TEST_F(StorageTest, CACHE_A_G_P_LazyInitializationWithoutDaemon)
    {
        ASSERT_TRUE(std::ofstream(config_file) << configured);
        EXPECT_EQ(Child("storageLazy", name).wait(), 0);
    }

    TEST_F(StorageTest, CACHE_H_I_J_M_Q_InitializationAndReopening)
    {
        simulated_minutes = platform::unknown_offset;
        Storage storage(path,sizes);
        simulated_minutes = 345;
        {
            auto access = storage.lock();
            EXPECT_FALSE(access->offsets().valid());
            LogEntry entry{.message="x"};
            ASSERT_TRUE(access->write_current(entry));
            EXPECT_EQ(entry.utc_offset_minutes, platform::unknown_offset);
        }
        const Storage refreshed(path);
        const auto first = storage.lock()->offsets();
        ASSERT_TRUE(first.valid());
        EXPECT_EQ(first.minutes[0],345);
        simulated_minutes = -60;
        const Storage concurrent(path);
        EXPECT_EQ(storage.lock()->offsets(), first);
        storage.lock()->publish_offsets({{1,10},{120},1});
        const Storage replaced(path);
        simulated_minutes = 345;
        const auto second = storage.lock()->offsets();
        ASSERT_TRUE(second.valid());
        EXPECT_EQ(second.minutes[0], -60);
        const auto samples = calendar_samples;
        {
            auto access = storage.lock();
            LogEntry entry{.monotonic_ns=second.edges[1] - access->metadata()->clock.time_base};
            ASSERT_TRUE(access->write_current(entry));
            EXPECT_EQ(entry.utc_offset_minutes, platform::unknown_offset);
        }
        EXPECT_EQ(samples,calendar_samples);
    }

    TEST_F(StorageTest, CACHE_N_ConcurrentRecordingAndPublication)
    {
        Storage writer(path,sizes);
        Storage publisher(path);
        const auto publish = [&](std::int16_t minutes) {
            publisher.lock()->publish_offsets({{0, UINT64_MAX}, {minutes}, 1});
        };
        publish(-300);
        std::barrier start(2);
        std::thread maintenance([&] {
            start.arrive_and_wait();
            for (int i = 0; i < 200; ++i)
                publish(i%2 ? 345 : -300);
        });
        start.arrive_and_wait();
        const auto calls = calendar_samples;
        for (int i = 0; i < 120; ++i) {
            LogEntry entry{.monotonic_ns=static_cast<std::uint64_t>(i), .message="x"};
            EXPECT_TRUE(writer.lock()->write_current(entry));
        }
        maintenance.join();
        EXPECT_EQ(calendar_samples,calls);
        auto access = writer.lock();
        ASSERT_EQ(access->validate(),RingError::none);
        const auto reader = access->buffer(0);
        ASSERT_TRUE(reader);
        EXPECT_EQ(reader->count(),120u);
        for (auto record : *reader) {
            EXPECT_TRUE(record.utc_offset_minutes() == -300 || record.utc_offset_minutes() == 345);
            EXPECT_EQ(record.message(),"x");
        }
    }

    TEST_F(StorageTest, ConcurrentDefaultCreationUsesOnePartition)
    {
        ASSERT_TRUE(std::ofstream(config_file) << configured);
        std::array<std::unique_ptr<Child>, 4> workers;
        for (auto& worker : workers)
            worker = std::make_unique<Child>("storageConfig", name);
        for (const auto& worker : workers)
            EXPECT_EQ(worker->wait(), 0);
        Storage data(data_file);
        auto access = data.lock();
        ASSERT_EQ(access->validate(), RingError::none);
        EXPECT_EQ(access->counter(), workers.size());
        EXPECT_EQ(access->severity_mapping(), configured_routes);
        EXPECT_EQ(access->buffer(1)->count(), workers.size());
    }

    TEST_F(StorageTest, ReopenAcrossProcessesAndPreserveClockCorrections)
    {
        EXPECT_THROW(Storage{path}, std::system_error);
        EXPECT_FALSE(fs::exists(path));
        StorageMetadata saved;
        {
            Storage data(path, sizes);
            auto access = data.lock();
            ASSERT_TRUE(access->metadata());
            saved = *access->metadata();
            EXPECT_NE(saved.storage_uuid, Uuid{});
            EXPECT_NE(saved.clock.boot_id, Uuid{});
            EXPECT_GT(saved.clock.timer_frequency, 0u);
            EXPECT_GT(saved.clock.time_base, 0u);
            saved.clock.correction_ns = -999;
            ASSERT_EQ(access->update_clock(saved.clock), RingError::none);
            EXPECT_EQ(access->write(0, {.message = "first"}).counter, 1u);
        }

        ASSERT_EQ(Child("storageWrite", name).wait(), 0);
        Storage opened(path);
        auto access = opened.lock();
        EXPECT_EQ(access->metadata(), saved);
        ASSERT_EQ(access->counter(), 2u);
        EXPECT_EQ(access->buffer(0)->first()->record.message(), "first");
        EXPECT_EQ(access->buffer(1)->last()->record.message(), "other");
        EXPECT_EQ(access->validate(), RingError::none);
    }


    TEST_F(StorageTest, DistinctFilesAndSharedLockAcrossHandles)
    {
        Storage first(path, sizes);
        Storage alias(directory / "." / "events");
        Storage second(directory / "another", sizes);
        {
            auto a = first.lock();
            auto b = second.lock();
            EXPECT_NE(a->metadata()->storage_uuid, b->metadata()->storage_uuid);
            ASSERT_TRUE(a->write(1, {}));
            EXPECT_EQ(b->counter(), 0u);
            a.require_recovery();
        }
        {
            auto access = alias.lock();
            EXPECT_TRUE(access.was_abandoned());
            EXPECT_EQ(access->counter(), 1u);
        }
        EXPECT_FALSE(first.lock().was_abandoned());
        EXPECT_FALSE(second.lock().was_abandoned());
    }


    TEST_F(StorageTest, ConcurrentCreationAndWrites)
    {
        std::array<std::unique_ptr<Child>, 4> workers;
        for (std::size_t i = 0; i < workers.size(); ++i)
            workers[i] = std::make_unique<Child>("storageRace" + std::to_string(i), name);
        for (const auto& worker : workers)
            EXPECT_EQ(worker->wait(), 0);

        Storage data(path);
        auto access = data.lock();
        ASSERT_EQ(access->validate(), RingError::none);
        ASSERT_EQ(access->counter(), 200u);
        EXPECT_GE(access->offsets().minutes[0], 100);
        EXPECT_LE(access->offsets().minutes[0], 103);
        std::array<int, 4> counts{};
        counter_t expected{};
        const auto reader = access->buffer(0);
        ASSERT_TRUE(reader);
        for (const auto& record : *reader) {
            ASSERT_LT(record.pid(), counts.size());
            ++counts[record.pid()];
            EXPECT_EQ(record.counter(), ++expected);
        }
        for (const auto count : counts)
            EXPECT_EQ(count, 50);
    }


    TEST_F(StorageTest, InterruptedCreationNeverPublishesPartialFile)
    {
        ASSERT_EQ(Child("storageCreate", name).wait(), interrupted);
        EXPECT_FALSE(fs::exists(path));
        ASSERT_EQ(staging_count(), 1);
        Storage retry(path, sizes);
        EXPECT_EQ(staging_count(), 0);
        ASSERT_EQ(retry.lock()->validate(), RingError::none);
        EXPECT_EQ(retry.lock()->counter(), 0u);
    }

    TEST_F(StorageTest, CleanupIsScopedToOneStorage)
    {
        Storage original(path, sizes);
        const auto id = original.lock()->metadata()->storage_uuid;
        // Canonical decimal halves of a UUID generated by new_uuid().
        const std::string suffix = ".lw-init-16384-9223372036854775808";
        const auto orphan = directory / ("events" + suffix);
        const auto another = directory / ("events" + suffix + ".old");
        const auto neighbor = directory / ("events2" + suffix);
        const auto text = directory / "events.lw-init-notes";
        const auto malformed = directory / "events.lw-init-18446744073709551616-9223372036854775808";
        const auto folder = directory / "events.lw-init-16385-9223372036854775808";
        const auto independent = directory / "events.lw-init-16386-9223372036854775808";
        const auto backup = directory / "events.lw-init-16387-9223372036854775808";
        const auto unrelated = directory / "events.lw-init-16388-9223372036854775808";
        ASSERT_TRUE(fs::copy_file(path, backup));
        std::ofstream(unrelated) << std::string(1024, 'x');
        Storage other(independent, sizes);
        ASSERT_TRUE(other.lock()->write(0, {.message = "keep"}));
        ASSERT_TRUE(fs::create_directory(folder));
        std::ofstream(orphan).close();
        for (const auto& file : {another, neighbor, text, malformed})
            std::ofstream(file) << "keep";

        Storage reopened(path);
        EXPECT_EQ(reopened.lock()->metadata()->storage_uuid, id);
        EXPECT_FALSE(fs::exists(orphan));
        EXPECT_TRUE(fs::is_directory(folder));
        EXPECT_EQ(fs::file_size(backup), fs::file_size(path));
        EXPECT_EQ(fs::file_size(unrelated), 1024u);
        for (const auto& file : {another, neighbor, text, malformed})
            EXPECT_EQ(fs::file_size(file), 4u);
        ASSERT_TRUE(fs::exists(independent));
        EXPECT_EQ(other.lock()->buffer(0)->first()->record.message(), "keep");
    }

    TEST_F(StorageTest, RetryCleansFullyInitializedButUnpublishedFile)
    {
        ASSERT_EQ(Child("storagePublish", name).wait(), interrupted);
        ASSERT_FALSE(fs::exists(path));
        ASSERT_EQ(staging_count(), 1);
        Storage retry(path, sizes);
        EXPECT_EQ(staging_count(), 0);
        EXPECT_EQ(retry.lock()->validate(), RingError::none);
    }

#ifndef _WIN32
    TEST_F(StorageTest, StagingCleanupSkipsLinks)
    {
        const auto target = directory / "notes";
        const auto link = directory / "events.lw-init-16384-9223372036854775808";
        const auto alias = directory / "events.lw-init-16385-9223372036854775808";
        std::ofstream(target) << "keep";
        fs::create_symlink(target, link);
        fs::create_hard_link(target, alias);
        Storage data(path, sizes);
        EXPECT_TRUE(fs::is_symlink(link));
        EXPECT_TRUE(fs::equivalent(alias, target));
        EXPECT_EQ(fs::file_size(target), 4u);
    }
#endif

#ifdef __linux__
    TEST_F(StorageTest, DifferentUserAndSymbolicAliasShareRecovery)
    {
        if (geteuid() != 0)
            GTEST_SKIP() << "Requires a privileged parent to drop the child identity";
        Storage owner(path, sizes);
        fs::create_symlink(path, directory / "alias");
        ASSERT_EQ(chown(directory.c_str(), 0, 65534), 0);
        ASSERT_EQ(chmod(directory.c_str(), 0750), 0);
        for (const auto& file : {path, directory / "events.lw-lock"}) {
            ASSERT_EQ(chown(file.c_str(), 0, 65534), 0);
            ASSERT_EQ(chmod(file.c_str(), 0660), 0);
        }
        ASSERT_EQ(Child("storageUser", name).wait(), 0);
        auto access = owner.lock();
        ASSERT_TRUE(access.was_abandoned());
        ASSERT_EQ(access->counter(), 1u);
        EXPECT_EQ(access->buffer(0)->first()->record.message(), "peer");
    }
#endif


    TEST_F(StorageTest, DeathDuringWriteAndRepeatedRecovery)
    {
        Storage data(path, sizes);
        const auto id = data.lock()->metadata()->storage_uuid;
        ASSERT_TRUE(data.lock()->write(1, {.message = "safe"}));
        ASSERT_EQ(Child("storageDie", name).wait(), interrupted);
        for (int i = 0; i < 2; ++i)
            ASSERT_EQ(Child("storageRecover", name).wait(), interrupted);
        {
            auto access = data.lock();
            EXPECT_TRUE(access.was_abandoned());
            ASSERT_EQ(access->validate(), RingError::none);
            EXPECT_EQ(access->metadata()->storage_uuid, id);
            EXPECT_EQ(access->buffer(0)->first()->record.message(), "survives");
            EXPECT_EQ(access->buffer(1)->first()->record.message(), "safe");
            const auto diagnostic = access->buffer(0)->last();
            ASSERT_TRUE(diagnostic);
            EXPECT_EQ(diagnostic->record.severity(), Severity::system);
            EXPECT_NE(diagnostic->record.message().find("ring=0"), std::string_view::npos);
            EXPECT_EQ(access->write(0, {}).counter, 4u);
        }
        EXPECT_FALSE(data.lock().was_abandoned());
    }


    TEST_F(StorageTest, ReopenAfterLastOwnerDies)
    {
        ASSERT_EQ(Child("storageDie", name).wait(), interrupted);
        Storage restored(path);
        auto access = restored.lock();
        EXPECT_FALSE(access.was_abandoned());
        EXPECT_EQ(access->counter(), 2u);
        EXPECT_EQ(access->buffer(0)->first()->record.message(), "survives");
        EXPECT_EQ(access->buffer(0)->last()->record.severity(), Severity::system);
        EXPECT_EQ(access->validate(), RingError::none);
    }


    TEST_F(StorageTest, TornCommitAndRepairInDifferentProcesses)
    {
        Storage data(path, sizes);
        ASSERT_TRUE(data.lock()->write(0, {.message = "first"}));
        ASSERT_EQ(Child("storageTornWrite", name).wait(), interrupted);
        ASSERT_EQ(Child("storageRecover", name).wait(), interrupted);
        auto access = data.lock();
        ASSERT_TRUE(access.was_abandoned());
        ASSERT_EQ(access->validate(), RingError::none);
        ASSERT_EQ(access->counter(), 3u);
        const auto reader = access->buffer(0);
        ASSERT_EQ(reader->count(), 3u);
        EXPECT_EQ(reader->first()->record.message(), "first");
        EXPECT_EQ(reader->from_end(1)->record.message(), "committing");
        EXPECT_EQ(reader->last()->record.severity(), Severity::system);
        EXPECT_EQ(access->write(1, {}).counter, 4u);
    }


    TEST_F(StorageTest, RejectOversizedCreationBeforeOpeningFile)
    {
        MappedFile file;
        EXPECT_THROW(static_cast<void>(file.open(path, maximum_storage_size + 1)), std::length_error);
        EXPECT_FALSE(fs::exists(path));
        const std::array<std::uint64_t, 1> oversized{maximum_storage_size};
        EXPECT_THROW((Storage{path, oversized}), std::invalid_argument);
        EXPECT_FALSE(fs::exists(path));
        EXPECT_EQ(staging_count(), 0u);
    }


    TEST_F(StorageTest, RecoveryReportsLinkRepairOnceAndKeepsRecords)
    {
        Storage data(path, sizes);
        MappedFile file;
        ASSERT_TRUE(file.open(path));
        {
            auto access = data.lock();
            for (auto message : {"one", "two", "three"})
                ASSERT_TRUE(access->write(1, {.message = message}));
            const auto tail = access->buffer(1)->last();
            ASSERT_TRUE(tail);
            auto bytes = fixture::records(fixture::ring(file.bytes(), sizes, 1));
            bytes[tail->offset + RecordHeader::Layout::offset<&RecordHeader::next_inv>()] ^= std::byte{1};
        }
        const auto attempts = recovery_attempts;
        data.verify();
        auto access = data.lock();
        EXPECT_FALSE(access.was_abandoned());
        EXPECT_EQ(recovery_attempts, attempts + 1);
        ASSERT_EQ(access->validate(), RingError::none);
        EXPECT_EQ(access->counter(), 4u);
        const auto ring = access->buffer(1);
        ASSERT_EQ(ring->count(), 3u);
        EXPECT_EQ(ring->first()->record.message(), "one");
        EXPECT_EQ(ring->from_end(1)->record.message(), "two");
        EXPECT_EQ(ring->last()->record.message(), "three");
        ASSERT_EQ(access->buffer(0)->count(), 1u);
        const auto report = access->buffer(0)->last()->record;
        EXPECT_EQ(report.counter(), 4u);
        EXPECT_EQ(report.severity(), Severity::system);
        EXPECT_EQ(report.tag(), "logweaver");
        EXPECT_EQ(report.message(), "storage repaired reason=record link available=3 recovered=3 discarded=0 "
                                    "counter=3->3 affected_rings=1 ring=1 recovered=3 discarded=0");
    }


    TEST_F(StorageTest, TinySystemRingDropsReportSilentlyWithoutAnotherRepair)
    {
        constexpr std::array<std::uint64_t, 2> small{RingBuffer::minimum_size, 4096};
        Storage data(path, small);
        {
            auto access = data.lock();
            ASSERT_TRUE(access->write(1, {.message = "preserve"}));
            MappedFile file;
            ASSERT_TRUE(file.open(path));
            file.bytes().front() ^= std::byte{1};
        }
        const auto attempts = recovery_attempts;
        testing::internal::CaptureStdout();
        testing::internal::CaptureStderr();
        EXPECT_NO_THROW(data.verify());
        EXPECT_NO_THROW(data.verify());
        EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
        EXPECT_EQ(testing::internal::GetCapturedStdout(), "");
        auto access = data.lock();
        EXPECT_FALSE(access.was_abandoned());
        EXPECT_EQ(recovery_attempts, attempts + 1);
        EXPECT_EQ(access->validate(), RingError::none);
        EXPECT_EQ(access->counter(), 1u);
        EXPECT_EQ(access->buffer(0)->count(), 0u);
        EXPECT_EQ(access->buffer(1)->first()->record.message(), "preserve");
        EXPECT_EQ(access->write(1, {.message = "next"}).counter, 2u);
    }


    TEST_F(StorageTest, FullSystemRingKeepsAllBytesUntilOrdinaryEviction)
    {
        constexpr std::array<std::uint64_t, 1> full{RingHeader::serialized_size + 2 * (length + 512)};
        Storage data(path, full);
        MappedFile file;
        ASSERT_TRUE(file.open(path));
        const auto region = fixture::ring(file.bytes(), full, 0);
        const std::string first(512, 'a'), second(512, 'b');
        std::vector<std::byte> before;
        {
            auto access = data.lock();
            ASSERT_TRUE(access->write_system({.message = first}));
            ASSERT_TRUE(access->write_system({.message = second}));
            before.assign(region.begin(), region.end());
            file.bytes().front() ^= std::byte{1};
        }
        testing::internal::CaptureStdout();
        testing::internal::CaptureStderr();
        EXPECT_NO_THROW(data.verify());
        EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
        EXPECT_EQ(testing::internal::GetCapturedStdout(), "");
        auto access = data.lock();
        EXPECT_FALSE(access.was_abandoned());
        ASSERT_EQ(access->validate(), RingError::none);
        EXPECT_TRUE(std::ranges::equal(region, before));
        EXPECT_EQ(access->counter(), 2u);
        const auto ring = access->buffer(0);
        EXPECT_EQ(ring->first()->record.message(), first);
        EXPECT_EQ(ring->last()->record.message(), second);
        const auto next = access->write(0, {.message = first});
        ASSERT_TRUE(next);
        EXPECT_EQ(next.evicted, 1u);
        EXPECT_EQ(next.counter, 3u);
        EXPECT_EQ(ring->first()->record.message(), second);
        EXPECT_EQ(ring->last()->record.message(), first);
        EXPECT_EQ(access->validate(), RingError::none);
    }

    TEST(StorageReportTest, MissingMetadataLeavesOriginalFailureAndBytesIntact)
    {
        std::vector<std::byte> memory(*RingBuffers::required_size(sizes));
        RingBuffers buffers(memory);
        ASSERT_EQ(buffers.initialize(sizes, fixture::metadata), RingError::none);
        ASSERT_TRUE(buffers.write(1, {.message = "keep"}));
        for (auto side : {0, 1})
            std::ranges::fill(storage::metadata_bytes(MutableBlob{memory}, side), std::byte{});
        const auto before = memory;
        const auto result = buffers.write(1, {.message = "declined"});
        ASSERT_EQ(result.error, RingError::metadata_lost);
        testing::internal::CaptureStdout();
        testing::internal::CaptureStderr();
        const auto inserted = Storage::report(buffers, "unavailable");
        EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
        EXPECT_EQ(testing::internal::GetCapturedStdout(), "");
        EXPECT_FALSE(inserted);
        EXPECT_EQ(buffers.validate(), result.error);
        EXPECT_EQ(memory, before);
    }


    TEST_F(StorageTest, LostIdentityBlocksAllAccessUntilRepaired)
    {
        Storage data(path, sizes);
        MappedFile file;
        ASSERT_TRUE(file.open(path));
        std::vector<std::byte> backup;
        {
            auto access = data.lock();
            ASSERT_TRUE(access->write(1, {.message = "keep"}));
            backup.assign(file.bytes().begin(), file.bytes().end());
            for (const auto side : {0, 1})
                std::ranges::fill(storage::metadata_bytes(file.bytes(), side), std::byte{});
            access.require_recovery();
        }
        const std::vector<std::byte> damaged(file.bytes().begin(), file.bytes().end());
        const auto attempts = recovery_attempts;
        testing::internal::CaptureStdout();
        testing::internal::CaptureStderr();
        EXPECT_THROW(data.verify(), StorageError);
        EXPECT_THROW(data.verify(), StorageError);
        EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
        EXPECT_EQ(testing::internal::GetCapturedStdout(), "");
        EXPECT_EQ(recovery_attempts, attempts + 2);
        try {
            static_cast<void>(data.lock());
            FAIL() << "Missing storage identity must prevent access";
        } catch (const StorageError& error) {
            EXPECT_EQ(error.error(), RingError::metadata_lost);
        }
        EXPECT_THROW((Storage{path, sizes}), std::runtime_error);
        EXPECT_THROW(static_cast<void>(data.lock()), std::runtime_error);
        EXPECT_TRUE(std::ranges::equal(damaged, file.bytes()));
        std::ranges::copy(storage::metadata_bytes(Blob{backup}, 0),
                          storage::metadata_bytes(file.bytes(), 0).begin());
        auto access = data.lock();
        EXPECT_TRUE(access.was_abandoned());
        EXPECT_EQ(access->validate(), RingError::none);
        for (auto side : {0, 1})
            EXPECT_TRUE(std::ranges::equal(storage::metadata_bytes(Blob{backup}, side),
                                            storage::metadata_bytes(file.bytes(), side)));
        EXPECT_EQ(access->buffer(1)->first()->record.message(), "keep");
        EXPECT_EQ(access->buffer(0)->last()->record.severity(), Severity::system);
        EXPECT_EQ(access->counter(), 2u);
    }


    TEST_F(StorageTest, NeverReformatEmptyTruncatedOrMismatchedFiles)
    {
        std::ofstream(path, std::ios::binary).close();
        EXPECT_THROW((Storage{path, sizes}), std::invalid_argument);
        EXPECT_EQ(fs::file_size(path), 0u);
        std::ofstream(path, std::ios::binary) << "broken";
        EXPECT_THROW((Storage{path, sizes}), std::runtime_error);
        EXPECT_EQ(fs::file_size(path), 6u);
        fs::remove(path);
        {
            Storage data(path, sizes);
            ASSERT_TRUE(data.lock()->write(0, {.message = "original"}));
        }
        auto wrong = sizes;
        std::swap(wrong[0], wrong[1]);
        EXPECT_THROW((Storage{path, wrong}), std::invalid_argument);
        Storage reopened(path);
        EXPECT_EQ(reopened.lock()->buffer(0)->first()->record.message(), "original");
    }

    TEST_F(StorageTest, VersionSixIsRejectedWithoutChangingTheFile)
    {
        Storage{path, sizes};
        MappedFile file;
        ASSERT_TRUE(file.open(path));
        const auto bytes = file.bytes();
        for (auto side : {0, 1}) {
            auto config = storage::config_bytes(bytes, side);
            config[7] = std::byte{7};
            fixture::checksum<storage::Config>(config);
        }
        const std::vector<std::byte> previous(bytes.begin(), bytes.end());
        try {
            Storage old(path, sizes);
            FAIL() << "Unexpected upgrade";
        } catch (const StorageError& error) {
            EXPECT_EQ(error.error(), RingError::unsupported_version);
        }
        EXPECT_TRUE(std::ranges::equal(bytes, previous));
    }

    TEST_F(StorageTest, PersistAndRecoverCustomSeverityMapping)
    {
        constexpr SeverityMapping mapping{0, 0, 0, 0, 1, 1, 1, 1};
        auto invalid = mapping;
        invalid.back() = sizes.size();
        EXPECT_THROW((Storage{path, sizes, invalid}), std::invalid_argument);
        EXPECT_FALSE(fs::exists(path));

        Uuid identity;
        {
            Storage data(path, sizes, mapping);
            auto access = data.lock();
            identity = access->metadata()->storage_uuid;
            ASSERT_EQ(access->write({.severity = Severity::critical}).counter, 1u);
            ASSERT_EQ(access->write({.severity = Severity::debug}).counter, 2u);
        }

        Storage reopened(path);
        EXPECT_THROW((Storage{path, sizes, SeverityMapping{}}), std::invalid_argument);
        {
            auto access = reopened.lock();
            EXPECT_FALSE(access.was_abandoned());
            EXPECT_EQ(access->severity_mapping(), mapping);
            EXPECT_EQ(access->buffer(1)->first()->record.severity(), Severity::critical);
            EXPECT_EQ(access->buffer(0)->first()->record.severity(), Severity::debug);

            // A live instance has remembered the entire discovered configuration.
            MappedFile file;
            ASSERT_TRUE(file.open(path));
            for (auto side : {0, 1})
                std::ranges::fill(storage::config_bytes(file.bytes(), side), std::byte{});
            access.require_recovery();
        }
        {
            auto access = reopened.lock();
            EXPECT_TRUE(access.was_abandoned());
            EXPECT_EQ(access->metadata()->storage_uuid, identity);
            EXPECT_EQ(access->severity_mapping(), mapping);
            EXPECT_EQ(access->total_count(), 3u);
            EXPECT_EQ(access->buffer(1)->last()->record.severity(), Severity::system);
            ASSERT_EQ(access->write_system({}).counter, 4u);
            EXPECT_EQ(access->buffer(1)->last()->record.severity(), Severity::system);
            EXPECT_EQ(access->validate(), RingError::none);
        }

        Storage peer(path, sizes, mapping);
        EXPECT_EQ(peer.lock()->severity_mapping(), mapping);
    }

    TEST_F(StorageTest, PartitionMismatchLeavesHealthyMutexClean)
    {
        Storage owner(path, sizes);
        ASSERT_TRUE(owner.lock()->write(0, {.message = "original"}));
        EXPECT_THROW((Storage{path, std::span{sizes}.first(1)}), std::invalid_argument);
        EXPECT_FALSE(owner.lock().was_abandoned());
        auto wrong = sizes;
        std::swap(wrong[0], wrong[1]);
        EXPECT_THROW((Storage{path, wrong}), std::invalid_argument);
        auto access = owner.lock();
        EXPECT_FALSE(access.was_abandoned());
        EXPECT_EQ(access->counter(), 1u);
        EXPECT_EQ(access->buffer(0)->first()->record.message(), "original");
    }


    TEST_F(StorageTest, FailedOpenPassesRecoveryObligationToExistingOwner)
    {
        Storage owner(path, sizes);
        MappedFile file;
        ASSERT_TRUE(file.open(path));
        const auto bytes = file.bytes();
        const std::vector<std::byte> saved(bytes.begin(), bytes.end());
        for (auto side : {0, 1})
            std::ranges::fill(storage::metadata_bytes(bytes, side), std::byte{});
        EXPECT_THROW((Storage{path, sizes}), StorageError);
        std::ranges::copy(storage::metadata_bytes(Blob{saved}, 0),
                          storage::metadata_bytes(bytes, 0).begin());
        {
            auto access = owner.lock();
            EXPECT_TRUE(access.was_abandoned());
            EXPECT_EQ(access->validate(), RingError::none);
        }
        EXPECT_FALSE(owner.lock().was_abandoned());
    }


    TEST_F(StorageTest, ChangedBootRefreshesOnlyClockMetadata)
    {
        StorageMetadata saved;
        {
            Storage data(path, sizes);
            auto access = data.lock();
            saved = *access->metadata();
            auto old = saved.clock;
            old.boot_id.low ^= 1;
            old.correction_ns = 100;
            old.time_base = 7;
            ASSERT_EQ(access->update_clock(old), RingError::none);
            ASSERT_TRUE(access->write(0, {.time_base = 7, .monotonic_ns = 99}));
        }
        Storage restored(path);
        auto access = restored.lock();
        const auto info = access->metadata();
        ASSERT_TRUE(info);
        EXPECT_EQ(info->storage_uuid, saved.storage_uuid);
        EXPECT_EQ(info->clock.boot_id, saved.clock.boot_id);
        EXPECT_GT(info->clock.time_base, 7u);
        EXPECT_EQ(info->clock.correction_ns, 0);
        EXPECT_EQ(access->counter(), 1u);
        const auto record = access->buffer(0)->first()->record;
        EXPECT_EQ(record.time_base(), 7u);
        EXPECT_EQ(record.monotonic_ns(), 99u);
    }


    void store_bytes(std::byte* destination, const void* source, std::size_t size) noexcept
    {
        if (destination == interrupt_store && size == RingState::serialized_size) {
            // Interrupt the committed state, after the record and links.
            std::memcpy(destination, source, size / 2);
            test::die(interrupted);
        }
        std::memcpy(destination, source, size);
    }

    namespace fault {

        platform::OffsetProvider offset_provider() noexcept { return calendar_sample; }

        void observe_crc(Blob) noexcept {}

        void observe_touch(std::byte value) noexcept
        {
            if (touches.count < touches.values.size())
                touches.values[touches.count] = std::to_integer<unsigned>(value);
            ++touches.count;
        }

        void storage_checkpoint(const char* stage, MutableBlob bytes)
        {
            if (std::string_view{stage} == "recovering")
                ++recovery_attempts;
            if (std::string_view{stage} == "locked")
                touches.at_lock = touches.count;
            if (interrupt_at != stage)
                return;
            if (interrupt_at == "creating" || interrupt_at == "publishing")
                test::die(interrupted);
            interrupt_store = bytes.data() + storage::data_offset(sizes.size());
        }

    } // namespace

} // namespace logweaver::impl

int storage_child(const std::string& action, const std::string& name)
{
    try {
        return logweaver::impl::run_child(action, name);
    } catch (const std::exception&) {
        return 16;
    }
}
