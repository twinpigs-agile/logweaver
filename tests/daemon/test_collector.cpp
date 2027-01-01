// File: tests/daemon/test_collector.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "../../src/daemon/collector.hpp"
#include "../../src/daemon/offsets.hpp"
#include "../../src/daemon/diagnostics.hpp"
#include "../../src/platform/clock.hpp"
#include "../ringbuffer/storage_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>


namespace logweaver::impl::daemon {

    namespace {

        namespace fs = std::filesystem;
        using Counters = std::vector<counter_t>;
        constexpr auto header = RecordHeader::serialized_size;
        constexpr auto unit = header + 1;
        constexpr auto overhead = RingHeader::serialized_size;
        constexpr std::array<std::uint64_t, 4> sizes{
            overhead + 6 * unit, overhead + 2 * unit, overhead + 4 * unit, overhead + 2 * unit
        };

        static_assert(std::is_abstract_v<Database>);
        static_assert(std::has_virtual_destructor_v<Database>);

        struct DatabaseFailure : std::exception {};

        using namespace std::chrono_literals;

        // Probe from another thread so even a recursive Windows mutex cannot
        // hide a delivery under ownership. Preserve any abandoned marker.
        struct Capture {
            explicit Capture(const fs::path& path) : marker(NamedMutex::File{path.string() + ".lw-lock"}) {}

            NamedMutex marker;
            std::future<bool> probe;
            std::vector<std::string> messages;
            std::vector<Level> levels;
            bool available{true};
            bool released{true};

            Destination destination() noexcept
            {
                return {this, [](void* context, Level level, const char* message) noexcept {
                    auto& self = *static_cast<Capture*>(context);
                    try {
                        self.messages.emplace_back(message);
                        self.levels.push_back(level);
                        if (self.released) {
                            self.probe = std::async(std::launch::async, [&self] {
                                return self.marker.lock().owns_lock();
                            });
                            // On regression, let the callback return before
                            // joining the blocked participant at teardown.
                            self.released = self.probe.wait_for(5s) == std::future_status::ready &&
                                            self.probe.get();
                        }
                        return self.available;
                    } catch (...) {
                        self.released = false;
                        return false;
                    }
                }};
            }
        };

        class FakeDatabase final : public Database {
        public:
            struct Attempt {
                Uuid id;
                std::size_t ring;
                ReadCursor cursor;
                bool full;
                std::uintptr_t first_address;
                Counters counters;
            };

            using Key = std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>;

            struct State {
                ingestion_id_t watermark{};
                std::map<Key, std::uint32_t> events;
                std::map<Key, Checkpoint> checkpoints;
            } committed;

            std::vector<std::size_t> reads;
            std::vector<Attempt> attempts;
            std::optional<std::size_t> fail_read;
            std::optional<std::size_t> fail_store;
            bool fail_after_commit{};
            std::function<void()> on_read;
            std::function<void()> on_store;

            DatabaseState database_state() override { return {{1, 2}, committed.watermark}; }

            counter_t maximum_counter(Uuid id) override
            {
                if (on_read)
                    on_read();
                counter_t maximum{};
                for (const auto& [key, checkpoint] : committed.checkpoints) {
                    if (id == Uuid{std::get<0>(key), std::get<1>(key)})
                        maximum = std::max(maximum, checkpoint.counter);
                }
                for (const auto& [key, crc] : committed.events) {
                    const auto [high, low, counter] = key;
                    if (id == Uuid{high, low})
                        maximum = std::max(maximum, counter);
                }
                return maximum;
            }

            std::optional<std::uint32_t> event_crc(Uuid id, counter_t counter) override
            {
                if (on_read)
                    on_read();
                const auto it = committed.events.find({id.high, id.low, counter});
                if (it == committed.events.end())
                    return std::nullopt;
                return it->second;
            }

            bool maintain() override
            {
                ADD_FAILURE() << "Maintenance belongs to the application loop";
                return false;
            }

            Checkpoint checkpoint(Uuid id, std::size_t ring) override
            {
                if (on_read)
                    on_read();
                reads.push_back(ring);
                if (fail_read == ring)
                    throw DatabaseFailure{};
                return committed.checkpoints[{id.high, id.low, ring}];
            }

            counter_t saved(Uuid id, std::size_t ring) const
            {
                const auto it = committed.checkpoints.find({id.high, id.low, ring});
                return it == committed.checkpoints.end() ? 0 : it->second.counter;
            }

            StoreResult store(Uuid id, std::size_t ring, const RingSnapshot& snapshot,
                              const CheckpointCrcs& restored = {}) override
            {
                if (on_store)
                    on_store();
                if (snapshot.empty())
                    return {};
                auto evidence = restored;
                for (const auto& [key, saved] : committed.checkpoints) {
                    const auto [high, low, source] = key;
                    if (id != Uuid{high, low} || !saved.counter)
                        continue;
                    if (source != ring && (saved.counter < snapshot.front().counter() ||
                                           saved.counter > snapshot.cursor().counter))
                        continue;
                    const auto row = committed.events.find({high, low, saved.counter});
                    if (row != committed.events.end() && row->second != saved.record_crc)
                        throw ConsistencyError("checkpoint CRC mismatch", source, saved.counter,
                                               saved.record_crc, row->second);
                    evidence.add(source, saved);
                }
                StoreResult result;
                const auto address = reinterpret_cast<std::uintptr_t>(snapshot.front().raw().data());
                Attempt attempt{id, ring, snapshot.cursor(), snapshot.full(), address, {}};
                auto transaction = committed;
                auto& progress = transaction.checkpoints[{id.high, id.low, ring}];
                for (auto record : snapshot) {
                    EXPECT_TRUE(check_integrity(record));
                    attempt.counters.push_back(record.counter());
                    const auto counter = record.counter();
                    const Key key{id.high, id.low, counter};
                    auto original = evidence.find(counter);
                    const auto it = transaction.events.find(key);
                    if (it != transaction.events.end()) {
                        if (original && *original != it->second)
                            throw ConsistencyError("checkpoint CRC mismatch", ring, counter, *original, it->second);
                        original = it->second;
                    }
                    if (original)
                        result.compare(record, *original);
                    else if (counter > progress.counter) {
                        transaction.events.emplace(key, record.crc());
                        ++transaction.watermark;
                    }
                    if (counter > progress.counter)
                        progress = {counter, original.value_or(record.crc())};
                }
                EXPECT_EQ(attempt.counters.back(), attempt.cursor.counter);
                attempts.push_back(std::move(attempt));

                if (fail_store == ring && !fail_after_commit)
                    throw DatabaseFailure{};
                committed = std::move(transaction);
                if (fail_store == ring)
                    throw DatabaseFailure{};
                return result;
            }
        };


        class CollectorTest : public ::testing::Test {
        protected:
            const fs::path directory = fs::temp_directory_path() /
                ("LogWeaverCollector" + std::to_string(platform::new_uuid().low));
            const fs::path path = directory / "events.lw";
            bool created{};
            FakeDatabase db;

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

            static void append(Storage& storage, std::initializer_list<std::size_t> indices)
            {
                auto access = storage.lock();
                for (auto ring : indices)
                    ASSERT_TRUE(access->write(ring, {.message = "x"}));
            }

            void damage(Storage& storage, std::size_t ring, std::size_t offset)
            {
                auto access = storage.lock();
                MappedFile file;
                ASSERT_TRUE(file.open(path));
                auto records = fixture::records(fixture::ring(file.bytes(), sizes, ring));
                ASSERT_LT(offset, records.size());
                records[offset] ^= std::byte{1};
            }
        };

    } // namespace


    TEST_F(CollectorTest, CACHE_J_K_L_M_Q_OFFSET_C_DaemonRefreshOutsideLock)
    {
        Storage storage(path,sizes);
        Capture capture(path);
        static thread_local Capture* observed;
        static thread_local int calls;
        static thread_local std::int16_t minutes;
        observed = &capture;
        calls = 0;
        minutes = -300;
        const auto sample = [](std::int64_t) noexcept {
            if (!calls++)
                observed->destination().write(Level::info,"calendar probe");
            return minutes;
        };
        DiagnosticStorage target{storage, capture.destination()};
        OffsetMaintenance daemon;
        storage.lock()->publish_offsets({});
        daemon.refresh(target,10000,sample);
        EXPECT_TRUE(capture.released);
        ASSERT_GT(calls,100);
        const auto schedule = storage.lock()->offsets();
        EXPECT_EQ(schedule.at(10000 * platform::second_ns),-300);
        const auto before = calls;
        daemon.refresh(target,10060,sample);
        EXPECT_LT(calls-before, 10);
        minutes = -270;
        daemon.refresh(target,10120,sample);
        EXPECT_EQ(storage.lock()->offsets().at(10120 * platform::second_ns),-270);
        daemon.refresh(target,1000000,sample);
        EXPECT_EQ(storage.lock()->offsets().at(1000000 * platform::second_ns),-270);
        daemon.refresh(target,10000,nullptr);
        EXPECT_FALSE(storage.lock()->offsets().valid());
        OffsetMaintenance restart;
        restart.refresh(target,10000,sample);
        EXPECT_EQ(storage.lock()->offsets().at(10000 * platform::second_ns),-270);
        observed = nullptr;
    }


    TEST_F(CollectorTest, CapacityOrderEmptyPassAndOneReusableBuffer)
    {
        Storage storage(path, sizes);
        const auto id = storage.lock()->metadata()->storage_uuid;
        Collector collector(storage, db);
        EXPECT_EQ(db.reads, (std::vector<std::size_t>{1, 3, 2, 0}));
        collector.collect_once();
        EXPECT_TRUE(db.attempts.empty());

        append(storage, {0, 2, 1, 3, 0, 2, 0, 0, 0, 0});
        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 4u);
        EXPECT_EQ(db.attempts[0].ring, 1u);
        EXPECT_EQ(db.attempts[1].ring, 3u);
        EXPECT_EQ(db.attempts[2].ring, 2u);
        EXPECT_EQ(db.attempts[3].ring, 0u);
        EXPECT_EQ(db.attempts[0].counters, Counters{3});
        EXPECT_EQ(db.attempts[1].counters, Counters{4});
        EXPECT_EQ(db.attempts[2].counters, (Counters{2, 6}));
        EXPECT_EQ(db.attempts[3].counters, (Counters{1, 5, 7, 8, 9, 10}));
        for (const auto& attempt : db.attempts) {
            EXPECT_EQ(attempt.id, id);
            EXPECT_EQ(attempt.first_address, db.attempts.front().first_address);
            EXPECT_TRUE(attempt.full);
            EXPECT_EQ(db.saved(id, attempt.ring), attempt.cursor.counter);
        }

        collector.collect_once();
        EXPECT_EQ(db.attempts.size(), 4u);
        EXPECT_EQ(db.reads.size(), 4u);
    }


    TEST_F(CollectorTest, IndependentCheckpointsAndPhysicalCursorAdvancement)
    {
        Storage storage(path, sizes);
        const auto id = storage.lock()->metadata()->storage_uuid;
        append(storage, {0, 1, 2, 0, 2, 1, 0});
        {
            auto access = storage.lock();
            for (const auto index : {0, 1, 2}) {
                const auto reader = access->buffer(index);
                for (auto record : *reader) {
                    if (record.counter() <= (index == 2 ? 5 : 2)) {
                        db.committed.events[{id.high, id.low, record.counter()}] = record.crc();
                        db.committed.checkpoints[{id.high, id.low, index}] = {record.counter(), record.crc()};
                    }
                }
            }
        }

        Collector collector(storage, db);
        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 2u);
        EXPECT_EQ(db.attempts[0].counters, Counters{6});
        EXPECT_EQ(db.attempts[1].counters, (Counters{4, 7}));
        EXPECT_TRUE(db.attempts[1].full);
        EXPECT_EQ(db.attempts[1].cursor, (ReadCursor{7, 2 * unit}));

        append(storage, {0, 2});
        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 4u);
        EXPECT_EQ(db.attempts[2].counters, Counters{9});
        EXPECT_TRUE(db.attempts[2].full);
        EXPECT_EQ(db.attempts[3].counters, Counters{8});
        EXPECT_FALSE(db.attempts[3].full);
        EXPECT_EQ(db.saved(id, 1), 6u);
    }


    TEST_F(CollectorTest, DatabaseCanLockAndOverwriteSourceDuringStore)
    {
        Storage storage(path, sizes);
        append(storage, {0, 0});
        db.on_read = [&] { EXPECT_EQ(storage.lock()->counter(), 2u); };
        db.on_store = [&] { append(storage, {0, 0, 0, 0, 0, 0, 0}); };
        Collector collector(storage, db);
        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 1u);
        EXPECT_EQ(db.attempts.front().counters, (Counters{1, 2}));

        db.on_store = {};
        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 2u);
        EXPECT_EQ(db.attempts.back().counters, (Counters{4, 5, 6, 7, 8, 9}));
    }


    TEST_F(CollectorTest, EvictionForcesFullRetryThenResumesIncrementally)
    {
        Storage storage(path, sizes);
        Collector collector(storage, db);
        append(storage, {0});
        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 1u);
        const auto saved = db.attempts.front().cursor;
        append(storage, {0, 0, 0, 0, 0, 0, 0, 0});
        std::array<std::byte, 6 * unit> copy{};
        auto partial = storage.lock()->buffer(0)->snapshot_after(saved, copy);
        ASSERT_TRUE(partial);
        EXPECT_EQ(partial.snapshot.validate(), RingError::full_snapshot_required);

        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 2u);
        EXPECT_TRUE(db.attempts.back().full);
        EXPECT_EQ(db.attempts.back().counters, (Counters{4, 5, 6, 7, 8, 9}));
        EXPECT_FALSE(storage.lock().was_abandoned());
        append(storage, {0});
        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 3u);
        EXPECT_FALSE(db.attempts.back().full);
        EXPECT_EQ(db.attempts.back().counters, Counters{10});
    }


    TEST_F(CollectorTest, FullRetryKeepsCommittedCounterWhenRepairRemovesCheckpointRecord)
    {
        Storage storage(path, sizes);
        Collector collector(storage, db);
        append(storage, {0, 0});
        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 1u);
        EXPECT_EQ(db.attempts.front().cursor, (ReadCursor{2, unit}));

        append(storage, {0, 0});
        damage(storage, 0, unit + header);
        storage.lock().require_recovery();
        // Recovery leaves record 1 before the hole at the saved position.
        // The full retry must exclude that already committed record.
        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 2u);
        EXPECT_TRUE(db.attempts.back().full);
        EXPECT_EQ(db.attempts.back().counters, (Counters{3, 4}));
        EXPECT_EQ(db.committed.events.size(), 4u);
        EXPECT_FALSE(storage.lock().was_abandoned());
    }


    TEST_F(CollectorTest, InvalidPayloadRepairsAndRetriesDuringSamePass)
    {
        Storage storage(path, sizes);
        const auto id = storage.lock()->metadata()->storage_uuid;
        Collector collector(storage, db);
        append(storage, {0, 0});
        collector.collect_once();
        append(storage, {0, 0, 0});
        damage(storage, 0, 3 * unit + header); // Record 4 has a bad CRC.
        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 2u);
        EXPECT_EQ(db.saved(id, 0), 5u);
        {
            auto access = storage.lock();
            EXPECT_FALSE(access.was_abandoned());
            EXPECT_EQ(access->validate(), RingError::none);
        }
        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 2u);
        EXPECT_EQ(db.attempts.back().counters, (Counters{3, 5}));
        EXPECT_TRUE(db.attempts.back().full);
        EXPECT_EQ(db.saved(id, 0), 5u);
    }


    TEST_F(CollectorTest, DamagedTailDuringAcquisitionDoesNotBlockOtherRings)
    {
        Storage storage(path, sizes);
        const auto id = storage.lock()->metadata()->storage_uuid;
        Collector collector(storage, db);
        append(storage, {1, 0, 1});
        damage(storage, 1, unit); // Record 3 cannot be decoded.
        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 2u);
        EXPECT_EQ(db.attempts.front().counters, Counters{1});
        EXPECT_EQ(db.attempts.back().counters, (Counters{2, 4}));
        EXPECT_EQ(db.saved(id, 1), 1u);
        EXPECT_EQ(storage.lock()->buffer(0)->last()->record.severity(), Severity::system);
        EXPECT_EQ(storage.lock()->validate(), RingError::none);

        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 2u);
        EXPECT_EQ(db.attempts.back().counters, (Counters{2, 4}));
        EXPECT_EQ(db.saved(id, 1), 1u);
        collector.collect_once();
        EXPECT_EQ(db.attempts.size(), 2u);
    }


    TEST_F(CollectorTest, EvictedCheckpointIsNormalButContradictoryDurableCrcStopsCollection)
    {
        Storage storage(path, sizes);
        const auto id = storage.lock()->metadata()->storage_uuid;
        append(storage, {1});
        Collector(storage, db).collect_once();
        append(storage, {1, 1, 1});
        Collector resumed(storage, db);
        resumed.collect_once();
        EXPECT_EQ(db.attempts.back().counters, (Counters{3, 4}));
        auto& saved = db.committed.checkpoints[{id.high, id.low, 1}];
        saved.record_crc ^= 1;
        const auto expected = saved;
        db.on_read = [&] { EXPECT_TRUE(storage.lock()->counter()); };
        EXPECT_THROW((Collector{storage, db}), ConsistencyError);
        EXPECT_EQ(saved, expected);
        auto access = storage.lock();
        const auto report = access->buffer(0)->last();
        ASSERT_TRUE(report);
        EXPECT_EQ(report->record.severity(), Severity::system);
        const auto message = report->record.message();
        EXPECT_NE(message.find("checkpoint CRC mismatch ring=1 counter=4"), message.npos);
        EXPECT_NE(message.find("expected_crc=" + std::to_string(saved.record_crc)), message.npos);
        EXPECT_NE(message.find("actual_crc=" + std::to_string(saved.record_crc ^ 1)), message.npos);
    }

    TEST_F(CollectorTest, RestoresFloorIncludingUncheckpointedEventsAndRestarts)
    {
        Storage storage(path, sizes);
        const auto id = storage.lock()->metadata()->storage_uuid;
        db.committed.events[{id.high, id.low, 8}] = 77;
        db.committed.checkpoints[{id.high, id.low, 1}] = {8, 77};
        db.committed.events[{id.high, id.low, 15}] = 55;
        db.on_read = [&] { EXPECT_TRUE(storage.lock()->counter()); };
        Collector collector(storage, db);
        {
            auto access = storage.lock();
            ASSERT_EQ(access->validate(), RingError::none);
            ASSERT_EQ(access->counter(), 16u);
            const auto diagnostic = access->buffer(0)->first();
            ASSERT_TRUE(diagnostic);
            EXPECT_NE(diagnostic->record.message().find("checkpoint=8 persisted=15 restored=15"),
                      std::string_view::npos);
            EXPECT_EQ(access->write(1, {}).counter, 17u);
        }
        collector.collect_once();
        EXPECT_EQ(db.saved(id, 1), 17u);
        Storage reopened(path);
        Collector restarted(reopened, db);
        restarted.collect_once();
        EXPECT_EQ(db.attempts.size(), 2u);
        EXPECT_EQ(reopened.lock()->counter(), 17u);
    }

    TEST_F(CollectorTest, RollbackCannotHideConflictingHistoryBelowAbsentCheckpoint)
    {
        Storage storage(path, sizes);
        const auto id = storage.lock()->metadata()->storage_uuid;
        append(storage, {1});
        const auto crc = storage.lock()->buffer(1)->first()->record.crc();
        db.committed.events[{id.high, id.low, 1}] = crc ^ 1;
        db.committed.events[{id.high, id.low, 7}] = 12;
        db.committed.checkpoints[{id.high, id.low, 1}] = {7, 12};
        EXPECT_NO_THROW((Collector{storage, db}));
        EXPECT_NO_THROW((Collector{storage, db}));
        EXPECT_EQ(db.event_crc(id, 1), crc ^ 1);
        EXPECT_TRUE(db.attempts.empty());
        EXPECT_GE(storage.lock()->counter().value(), 7u);
        EXPECT_EQ(storage.lock()->buffer(1)->first()->record.crc(), crc);
        EXPECT_EQ(db.saved(id, 1), 7u);
    }

    TEST_F(CollectorTest, IdentityCollisionPreservesLiveRecordsAndAllowsFurtherPasses)
    {
        Storage storage(path, sizes);
        const auto id = storage.lock()->metadata()->storage_uuid;
        Collector collector(storage, db);
        append(storage, {1});
        const auto crc = storage.lock()->buffer(1)->first()->record.crc();
        db.committed.events[{id.high, id.low, 1}] = crc ^ 1;
        db.committed.events[{id.high, id.low, 90}] = 1;
        append(storage, {2});
        collector.collect_once();
        const auto global = storage.lock()->counter();
        ASSERT_GE(*global, 90u);
        const auto attempts = db.attempts.size();
        collector.collect_once();
        EXPECT_EQ(db.attempts.size(), attempts);
        EXPECT_EQ(storage.lock()->counter(), global);
        EXPECT_EQ(storage.lock()->buffer(1)->first()->record.crc(), crc);
        EXPECT_EQ(db.checkpoint(id, 1), (Checkpoint{1, crc ^ 1}));
        EXPECT_EQ(db.saved(id, 2), 2u);
        append(storage, {1});
        collector.collect_once();
        EXPECT_EQ(db.saved(id, 1), *global + 1);
        EXPECT_EQ(db.attempts.back().counters, Counters{*global + 1});
    }


    TEST_F(CollectorTest, StoreFailurePublishesNeitherDiagnosticNorCursorAndLostAckIsRetryable)
    {
        constexpr std::array<std::uint64_t, 2> large{8192, 4096};
        Storage storage(path, large);
        const auto id = storage.lock()->metadata()->storage_uuid;
        Collector collector(storage, db);
        append(storage, {1, 1});
        const auto crc = storage.lock()->buffer(1)->last()->record.crc();
        db.committed.events[{id.high, id.low, 2}] = crc ^ 1;
        db.fail_store = 1;
        EXPECT_THROW(collector.collect_once(), DatabaseFailure);
        EXPECT_EQ(db.saved(id, 1), 0u);
        EXPECT_FALSE(db.event_crc(id, 1));
        EXPECT_EQ(storage.lock()->buffer(0)->count(), 0u);
        db.fail_after_commit = true;
        EXPECT_THROW(collector.collect_once(), DatabaseFailure);
        EXPECT_EQ(db.checkpoint(id, 1), (Checkpoint{2, crc ^ 1}));
        EXPECT_EQ(storage.lock()->buffer(0)->count(), 0u);
        db.fail_store.reset();
        collector.collect_once();
        ASSERT_GE(db.attempts.size(), 3u);
        EXPECT_EQ(db.attempts[2].counters, (Counters{1, 2}));
        EXPECT_EQ(db.event_crc(id, 2), crc ^ 1);
        const auto report = storage.lock()->buffer(0)->last();
        ASSERT_TRUE(report);
        const auto message = report->record.message();
        EXPECT_NE(message.find("phase=store storage="), message.npos);
        EXPECT_NE(message.find("ring=1 counter=2"), message.npos);
        EXPECT_NE(message.find("persisted_crc=" + std::to_string(crc ^ 1)), message.npos);
        EXPECT_NE(message.find("incoming_crc=" + std::to_string(crc)), message.npos);
        EXPECT_NE(message.find("collisions=1 incoming event discarded"), message.npos);
        collector.collect_once();
        EXPECT_EQ(storage.lock()->buffer(0)->count(), 1u);
    }


    TEST_F(CollectorTest, SystemCollisionsAreAggregatedWithoutFeedbackOrImmediateRepeat)
    {
        constexpr std::array<std::uint64_t, 1> large{128 * 1024};
        Storage storage(path, large);
        const auto id = storage.lock()->metadata()->storage_uuid;
        {
            auto access = storage.lock();
            for (int i = 0; i < 500; ++i)
                ASSERT_TRUE(access->write_system({.message = "live"}, false));
            const auto system = access->buffer(0);
            ASSERT_TRUE(system);
            for (const auto record : *system)
                db.committed.events[{id.high, id.low, record.counter()}] = record.crc() ^ 1;
        }
        Collector collector(storage, db);
        ASSERT_EQ(storage.lock()->buffer(0)->count(), 501u);
        const auto last = storage.lock()->buffer(0)->last();
        ASSERT_TRUE(last);
        EXPECT_NE(last->record.message().find("collisions=500"), std::string_view::npos);
        EXPECT_NE(last->record.message().find("phase=reconciliation"), std::string_view::npos);
        collector.collect_once();
        collector.collect_once();
        collector.collect_once();
        EXPECT_EQ(storage.lock()->counter(), 501u);
        EXPECT_EQ(db.saved(id, 0), 501u);
        EXPECT_EQ(db.attempts.size(), 1u);
    }


    TEST_F(CollectorTest, LocalDiagnosticKeepsSurvivorsWithoutExternalCopy)
    {
        Storage data(path, sizes);
        append(data, {0});
        Capture capture(path);
        DiagnosticStorage log{data, capture.destination()};
        log.report("local only");
        EXPECT_TRUE(capture.messages.empty());
        auto access = data.lock();
        ASSERT_EQ(access->validate(), RingError::none);
        ASSERT_EQ(access->buffer(0)->count(), 2u);
        EXPECT_EQ(access->buffer(0)->first()->record.message(), "x");
        const auto latest = access->buffer(0)->last()->record;
        EXPECT_EQ(latest.severity(), Severity::system);
        EXPECT_EQ(latest.message(), "local only");
        EXPECT_EQ(latest.counter(), 2u);
    }

    TEST_F(CollectorTest, FullSystemFallbackDoesNotEvictRetryOrChangeCounter)
    {
        Storage data(path, sizes);
        append(data, {0, 0, 0, 0, 0, 0});
        MappedFile file;
        ASSERT_TRUE(file.open(path));
        std::vector<std::byte> before;
        {
            auto access = data.lock();
            before.assign(file.bytes().begin(), file.bytes().end());
        }
        for (bool available : {true, false}) {
            Capture capture(path);
            capture.available = available;
            DiagnosticStorage log{data, capture.destination()};
            log.report("full %s");
            ASSERT_EQ(capture.messages.size(), 1u);
            EXPECT_TRUE(capture.messages.front().ends_with("full %s"));
            EXPECT_TRUE(capture.released);
            auto access = data.lock();
            EXPECT_FALSE(access.was_abandoned());
            EXPECT_TRUE(std::ranges::equal(file.bytes(), before));
            EXPECT_EQ(access->counter(), 6u);
        }
        EXPECT_EQ(data.lock()->write(1, {}).counter, 7u);
    }

    TEST_F(CollectorTest, RecoveryPrecedesEnclosingReportAfterRelease)
    {
        constexpr std::array<std::uint64_t, 2> small{RingBuffer::minimum_size, 4096};
        Storage data(path, small);
        MappedFile file;
        ASSERT_TRUE(file.open(path));
        {
            auto access = data.lock();
            ASSERT_TRUE(access->write(1, {.message = "survivor"}));
            file.bytes().front() ^= std::byte{1};
            access.require_recovery();
        }
        Capture capture(path);
        capture.available = false;
        DiagnosticStorage log{data, capture.destination()};
        log.report("second");
        ASSERT_EQ(capture.messages.size(), 2u);
        EXPECT_NE(capture.messages[0].find("storage repaired"), std::string::npos);
        EXPECT_TRUE(capture.messages[1].ends_with("second"));
        EXPECT_TRUE(capture.released);
        auto access = data.lock();
        EXPECT_FALSE(access.was_abandoned());
        EXPECT_EQ(access->validate(), RingError::none);
        EXPECT_EQ(access->buffer(1)->first()->record.message(), "survivor");
        EXPECT_EQ(access->write(1, {}).counter, 2u);
    }

    TEST_F(CollectorTest, FailedAccessDefersAndSuccessfulValidationResetsSuppression)
    {
        Storage data(path, sizes);
        MappedFile file;
        ASSERT_TRUE(file.open(path));
        Capture capture(path);
        DiagnosticStorage log{data, capture.destination()};
        for (unsigned attempt : {1u, 2u}) {
            std::vector<std::byte> backup;
            {
                auto access = data.lock();
                backup.assign(file.bytes().begin(), file.bytes().end());
                for (auto side : {0, 1})
                    std::ranges::fill(storage::metadata_bytes(file.bytes(), side), std::byte{});
                access.require_recovery();
            }
            try {
                static_cast<void>(log.lock());
                FAIL() << "missing identity granted access";
            } catch (const StorageError& error) {
                EXPECT_EQ(error.error(), RingError::metadata_lost);
                EXPECT_TRUE(error.during_repair());
            }
            EXPECT_THROW(log.verify(), StorageError);
            ASSERT_EQ(capture.messages.size(), attempt);
            EXPECT_TRUE(capture.messages.back().starts_with("storage recovery failed reason="));
            EXPECT_EQ(capture.levels.back(), Level::error);
            EXPECT_TRUE(capture.released);
            {
                auto guard = capture.marker.lock();
                ASSERT_EQ(guard.status(), NamedMutex::Acquisition::abandoned);
                std::ranges::copy(backup, file.bytes().begin());
            }
            EXPECT_NO_THROW(log.verify());
        }
    }

    TEST_F(CollectorTest, PendingOpenOutlivesBothConstructorExitPaths)
    {
        constexpr std::array<std::uint64_t, 1> small{RingBuffer::minimum_size};
        Storage owner(path, small);
        MappedFile file;
        ASSERT_TRUE(file.open(path));
        Capture capture(path);
        const auto reopen = [&] {
            PendingRecovery pending(capture.destination());
            Storage opened(path, {}, std::nullopt, &pending.report);
            EXPECT_TRUE(capture.messages.empty());
            EXPECT_EQ(opened.lock()->validate(), RingError::none);
        };
        {
            auto access = owner.lock();
            file.bytes().front() ^= std::byte{1};
        }
        EXPECT_NO_THROW(reopen());
        ASSERT_EQ(capture.messages.size(), 1u);
        EXPECT_NE(capture.messages.front().find("storage repaired"), std::string::npos);
        {
            auto access = owner.lock();
            for (auto side : {0, 1})
                std::ranges::fill(storage::metadata_bytes(file.bytes(), side), std::byte{});
        }
        EXPECT_THROW(reopen(), StorageError);
        ASSERT_EQ(capture.messages.size(), 2u);
        EXPECT_EQ(capture.levels.back(), Level::error);
        EXPECT_TRUE(capture.released);
    }

    TEST_F(CollectorTest, SlowDestinationAllowsAnotherOwnerToWrite)
    {
        constexpr std::array<std::uint64_t, 2> small{RingBuffer::minimum_size, 4096};
        Storage data(path, small);
        Storage other(path);
        struct Gate {
            std::promise<void> entered;
            std::promise<void> resume;
        } gate;
        auto entered = gate.entered.get_future();
        DiagnosticStorage log{data, {&gate, [](void* context, Level, const char*) noexcept {
            auto& sync = *static_cast<Gate*>(context);
            sync.entered.set_value();
            return sync.resume.get_future().wait_for(10s) == std::future_status::ready;
        }}};
        auto sender = std::async(std::launch::async, [&] { log.report("blocked"); });
        const auto started = entered.wait_for(5s);
        auto writer = std::async(std::launch::async, [&] { return other.lock()->write(1, {}); });
        const auto progress = writer.wait_for(5s);
        const auto blocked = sender.wait_for(0s);
        gate.resume.set_value();
        sender.get();
        EXPECT_EQ(started, std::future_status::ready);
        EXPECT_EQ(progress, std::future_status::ready);
        EXPECT_EQ(blocked, std::future_status::timeout);
        EXPECT_EQ(writer.get().counter, 1u);
    }

    TEST_F(CollectorTest, PendingTextOwnsUtf8PrefixAndExactFit)
    {
        Capture capture(path);
        {
            PendingRecovery pending(capture.destination());
            const auto prepare = [&] {
                const auto text = std::string(1019, 'x') + "\xe2\x82\xac" + "more";
                pending.report.capture(text);
            };
            prepare();
            EXPECT_TRUE(capture.messages.empty());
        }
        ASSERT_EQ(capture.messages.size(), 1u);
        const std::string prefix = "SYSTEM diagnostic unavailable: ";
        EXPECT_EQ(capture.messages.front(), prefix + std::string(1020 - prefix.size(), 'x') + "...");
        RecoveryReport clipped;
        clipped.capture(std::string(1019, 'x') + "\xe2\x82\xac" + "more");
        EXPECT_EQ(std::string(clipped.message), std::string(1019, 'x') + "...");
        RecoveryReport exact;
        exact.capture(std::string(1023, 'a'));
        EXPECT_EQ(std::string(exact.message), std::string(1023, 'a'));
    }

    TEST(DiagnosticRoutingTest, ExecutionModesSelectLocalDestinations)
    {
        EXPECT_EQ(target_for(Execution::foreground), Target::standard_error);
        EXPECT_EQ(target_for(Execution::posix_background), Target::local_syslog);
        EXPECT_EQ(target_for(Execution::windows_background), Target::event_log);
        EXPECT_EQ(target_for(Execution::windows_service), Target::event_log);
    }

    TEST_F(CollectorTest, RollbackAndCollisionReportsFollowCommitAndRelease)
    {
        constexpr std::array<std::uint64_t, 2> small{RingBuffer::minimum_size, 4096};
        Storage data(path, small);
        const auto id = data.lock()->metadata()->storage_uuid;
        Capture capture(path);
        capture.available = false;
        Collector collector(data, db, capture.destination());
        append(data, {1});
        const auto crc = data.lock()->buffer(1)->first()->record.crc();
        db.committed.events[{id.high, id.low, 1}] = crc ^ 1;
        db.committed.events[{id.high, id.low, 12}] = 1;
        db.fail_store = 1;
        EXPECT_THROW(collector.collect_once(), DatabaseFailure);
        EXPECT_TRUE(capture.messages.empty());
        db.fail_store.reset();
        collector.collect_once();
        ASSERT_EQ(capture.messages.size(), 2u);
        EXPECT_TRUE(capture.messages[0].ends_with("counter rollback: global=1 checkpoint=1 persisted=12 restored=12"));
        EXPECT_NE(capture.messages[1].find("event identity collision: phase=store"), std::string::npos);
        EXPECT_NE(capture.messages[1].find("collisions=1"), std::string::npos);
        EXPECT_TRUE(capture.released);
        EXPECT_EQ(data.lock()->counter(), 12u);
        EXPECT_EQ(db.saved(id, 1), 1u);
        EXPECT_EQ(db.event_crc(id, 1), crc ^ 1);
        collector.collect_once();
        EXPECT_EQ(capture.messages.size(), 2u);
    }

    TEST_F(CollectorTest, DaemonReportsUnavailableRecoveryAndSuppressesRepeatedFailures)
    {
        constexpr std::array<std::uint64_t, 1> small{RingBuffer::minimum_size};
        Storage data(path, small);
        DiagnosticStorage reporting{data, {}};
        MappedFile file;
        ASSERT_TRUE(file.open(path));
        {
            auto access = data.lock();
            file.bytes().front() ^= std::byte{1};
        }
        testing::internal::CaptureStderr();
        EXPECT_NO_THROW(reporting.verify());
        const auto report = testing::internal::GetCapturedStderr();
        EXPECT_NE(report.find("SYSTEM diagnostic unavailable: storage repaired"), report.npos);
        {
            auto access = data.lock();
            ASSERT_EQ(access->validate(), RingError::none);
            EXPECT_EQ(access->counter(), 0u);
            for (auto side : {0, 1})
                std::ranges::fill(storage::metadata_bytes(file.bytes(), side), std::byte{});
            access.require_recovery();
        }
        testing::internal::CaptureStderr();
        EXPECT_THROW(reporting.verify(), StorageError);
        EXPECT_THROW(reporting.verify(), StorageError);
        const auto failure = testing::internal::GetCapturedStderr();
        EXPECT_NE(failure.find("storage recovery failed"), failure.npos);
        EXPECT_EQ(failure.find("storage recovery failed"), failure.rfind("storage recovery failed"));
    }


    TEST_F(CollectorTest, FullSystemRingCannotLoseRecordsToCollisionReports)
    {
        Storage storage(path, sizes);
        const auto id = storage.lock()->metadata()->storage_uuid;
        append(storage, {0, 0, 0, 0, 0, 0, 1});
        const auto crc = storage.lock()->buffer(0)->first()->record.crc();
        db.committed.events[{id.high, id.low, 1}] = crc ^ 1;
        testing::internal::CaptureStderr();
        Collector collector(storage, db);
        collector.collect_once();
        const auto report = testing::internal::GetCapturedStderr();
        EXPECT_NE(report.find("SYSTEM diagnostic unavailable: event identity collision"), report.npos);
        EXPECT_EQ(storage.lock()->counter(), 7u);
        EXPECT_EQ(storage.lock()->buffer(0)->first()->record.crc(), crc);
        EXPECT_EQ(db.saved(id, 0), 6u);
        EXPECT_EQ(db.saved(id, 1), 7u);
        EXPECT_EQ(db.event_crc(id, 1), crc ^ 1);
    }


    TEST_F(CollectorTest, ContradictoryDurableMetadataStillStopsFurtherPasses)
    {
        Storage storage(path, sizes);
        const auto id = storage.lock()->metadata()->storage_uuid;
        Capture capture(path);
        Collector collector(storage, db, capture.destination());
        append(storage, {1});
        db.committed.checkpoints[{id.high, id.low, 0}] = {1, 22};
        db.committed.checkpoints[{id.high, id.low, 2}] = {1, 23};
        EXPECT_THROW(collector.collect_once(), ConsistencyError);
        db.committed.checkpoints.clear();
        EXPECT_THROW(collector.collect_once(), ConsistencyError);
        EXPECT_EQ(db.saved(id, 1), 0u);
        ASSERT_EQ(capture.messages.size(), 1u);
        EXPECT_EQ(capture.levels.front(), Level::error);
        EXPECT_TRUE(capture.messages.front().starts_with("synchronization stopped: contradictory checkpoints"));
        EXPECT_TRUE(capture.released);
    }

    TEST_F(CollectorTest, FailedReconciliationPreservesConsistencyError)
    {
        Storage storage(path, sizes);
        const auto id = storage.lock()->metadata()->storage_uuid;
        Capture capture(path);
        capture.available = false;
        Collector collector(storage, db, capture.destination());
        append(storage, {1});
        db.committed.checkpoints[{id.high, id.low, 0}] = {1, 22};
        db.committed.checkpoints[{id.high, id.low, 2}] = {1, 23};
        db.on_read = [] { throw std::runtime_error("unavailable floor"); };
        try {
            collector.collect_once();
            FAIL() << "contradictory checkpoints must stop collection";
        } catch (const ConsistencyError& error) {
            EXPECT_STREQ(error.what(), "contradictory checkpoints ring=2 counter=1 expected_crc=22 actual_crc=23");
            EXPECT_TRUE(error.reported);
        }
        ASSERT_EQ(capture.messages.size(), 1u);
        EXPECT_TRUE(capture.messages.front().ends_with("reconciliation failed: unavailable floor"));
        EXPECT_TRUE(capture.released);
        EXPECT_EQ(storage.lock()->counter(), 1u);
    }

    TEST_F(CollectorTest, CorruptCheckpointIsRepairedBeforeFirstPass)
    {
        Storage storage(path, sizes);
        const auto id = storage.lock()->metadata()->storage_uuid;
        append(storage, {1});
        Collector(storage, db).collect_once();
        append(storage, {1});
        damage(storage, 1, header);
        Collector resumed(storage, db);
        {
            auto access = storage.lock();
            EXPECT_FALSE(access.was_abandoned());
            EXPECT_EQ(access->validate(), RingError::none);
            const auto diagnostic = access->buffer(0)->first();
            ASSERT_TRUE(diagnostic);
            EXPECT_EQ(diagnostic->record.severity(), Severity::system);
            for (const auto* part : {"reason=record/CRC", "available=2", "recovered=1",
                                     "discarded=1", "counter=2->2", "ring=1"})
                EXPECT_NE(diagnostic->record.message().find(part), std::string_view::npos) << part;
        }
        resumed.collect_once();
        EXPECT_EQ(db.saved(id, 1), 2u);
        EXPECT_EQ(db.saved(id, 0), 3u);
    }

    TEST_F(CollectorTest, CheckpointFailureAbortsInitialization)
    {
        Storage storage(path, sizes);
        db.fail_read = 3;
        EXPECT_THROW((Collector{storage, db}), DatabaseFailure);
        EXPECT_EQ(db.reads, (std::vector<std::size_t>{1, 3}));
        EXPECT_TRUE(db.attempts.empty());
        EXPECT_FALSE(storage.lock().was_abandoned());
        db.fail_read.reset();
        EXPECT_NO_THROW((Collector{storage, db}));
    }


    TEST_F(CollectorTest, FailedTransactionStopsPassAndRetriesFromLastSuccess)
    {
        Storage storage(path, sizes);
        const auto id = storage.lock()->metadata()->storage_uuid;
        Collector collector(storage, db);
        append(storage, {0, 1, 2, 2});
        db.fail_store = 2;
        EXPECT_THROW(collector.collect_once(), DatabaseFailure);
        ASSERT_EQ(db.attempts.size(), 2u);
        EXPECT_EQ(db.attempts[0].ring, 1u);
        EXPECT_EQ(db.attempts[1].counters, (Counters{3, 4}));
        EXPECT_EQ(db.saved(id, 1), 2u);
        EXPECT_EQ(db.saved(id, 2), 0u);
        EXPECT_EQ(db.saved(id, 0), 0u);
        EXPECT_EQ(db.committed.events.size(), 1u);
        EXPECT_FALSE(storage.lock().was_abandoned());

        append(storage, {2});
        db.fail_store.reset();
        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 4u);
        EXPECT_EQ(db.attempts[2].counters, (Counters{3, 4, 5}));
        EXPECT_EQ(db.attempts[3].counters, Counters{1});
        EXPECT_EQ(db.committed.events.size(), 5u);
        EXPECT_EQ(db.reads.size(), 4u);
    }


    TEST_F(CollectorTest, UncertainCommitRetriesIdempotently)
    {
        Storage storage(path, sizes);
        const auto id = storage.lock()->metadata()->storage_uuid;
        Collector collector(storage, db);
        append(storage, {0, 0});
        collector.collect_once();
        append(storage, {0, 0});
        db.fail_store = 0;
        db.fail_after_commit = true;
        EXPECT_THROW(collector.collect_once(), DatabaseFailure);
        EXPECT_EQ(db.last_ingestion_id(), 4);
        EXPECT_EQ(db.saved(id, 0), 4u);
        EXPECT_EQ(db.committed.events.size(), 4u);

        append(storage, {0});
        db.fail_store.reset();
        collector.collect_once();
        ASSERT_EQ(db.attempts.size(), 3u);
        EXPECT_EQ(db.attempts[1].counters, (Counters{3, 4}));
        EXPECT_EQ(db.attempts[2].counters, (Counters{3, 4, 5}));
        EXPECT_FALSE(db.attempts[2].full);
        EXPECT_EQ(db.committed.events.size(), 5u);
        EXPECT_EQ(db.saved(id, 0), 5u);
        EXPECT_EQ(db.last_ingestion_id(), 5);
    }


    TEST_F(CollectorTest, RestartReloadsCheckpointsAndSeparatesStorageIdentities)
    {
        Uuid original;
        {
            Storage storage(path, sizes);
            original = storage.lock()->metadata()->storage_uuid;
            append(storage, {0, 2, 0});
            Collector collector(storage, db);
            collector.collect_once();
        }

        Storage reopened(path);
        append(reopened, {0, 2});
        Collector resumed(reopened, db);
        resumed.collect_once();
        ASSERT_EQ(db.attempts.size(), 4u);
        EXPECT_EQ(db.attempts[2].counters, Counters{5});
        EXPECT_EQ(db.attempts[3].counters, Counters{4});
        EXPECT_TRUE(db.attempts[3].full);
        EXPECT_EQ(db.saved(original, 0), 4u);
        EXPECT_EQ(db.saved(original, 2), 5u);

        Storage other(directory / "other.lw", sizes);
        const auto second = other.lock()->metadata()->storage_uuid;
        ASSERT_NE(second, original);
        append(other, {0});
        Collector independent(other, db);
        independent.collect_once();
        EXPECT_EQ(db.saved(second, 0), 1u);
        EXPECT_EQ(db.saved(original, 0), 4u);
        EXPECT_EQ(db.committed.events.size(), 6u);
    }

} // namespace logweaver::impl::daemon
