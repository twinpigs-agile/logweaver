// File: tests/storage/test_storage.cpp
#include "../platform/process.hpp"
#include "../../src/storage/storage.hpp"
#include "../../src/ringbuffer/storageformat.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <thread>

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

        std::string_view interrupt_at;
        std::byte* interrupt_store{};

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

        int run_child(const std::string& action, const std::string& name)
        {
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
                Storage data(path, sizes);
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
            bool created{};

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
            EXPECT_EQ(access->write(0, {}).counter, 3u);
        }
        EXPECT_FALSE(data.lock().was_abandoned());
    }


    TEST_F(StorageTest, ReopenAfterLastOwnerDies)
    {
        ASSERT_EQ(Child("storageDie", name).wait(), interrupted);
        Storage restored(path);
        auto access = restored.lock();
        EXPECT_FALSE(access.was_abandoned());
        EXPECT_EQ(access->counter(), 1u);
        EXPECT_EQ(access->buffer(0)->first()->record.message(), "survives");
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
        ASSERT_EQ(access->counter(), 2u);
        const auto reader = access->buffer(0);
        ASSERT_EQ(reader->count(), 2u);
        EXPECT_EQ(reader->first()->record.message(), "first");
        EXPECT_EQ(reader->last()->record.message(), "committing");
        EXPECT_EQ(access->write(1, {}).counter, 3u);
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
        EXPECT_TRUE(std::ranges::equal(backup, file.bytes()));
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

    TEST_F(StorageTest, PersistAndRecoverCustomSeverityMapping)
    {
        constexpr SeverityMapping mapping{1, 1, 1, 1, 0, 0, 0, 0};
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
            EXPECT_EQ(access->total_count(), 2u);
            ASSERT_EQ(access->write_system({}).counter, 3u);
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

        void observe_crc(Blob) noexcept {}

        void storage_checkpoint(const char* stage, MutableBlob bytes)
        {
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
