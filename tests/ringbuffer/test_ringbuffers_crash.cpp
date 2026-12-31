// File: tests/ringbuffer/test_ringbuffers_crash.cpp
// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include "storage_fixture.hpp"

#include "../../src/ringbuffer/ringbuffers.hpp"
#include "write_trace.hpp"

#include <algorithm>
#include <array>


namespace logweaver::impl {

    namespace fault {

        extern std::size_t iterator_seeks;
        static Blob watched;
        static std::size_t payload_checks{};

        void observe_crc(Blob bytes) noexcept
        {
            if (overlaps(bytes, watched))
                ++payload_checks;
        }

    } // namespace fault

    namespace {

        using namespace fault;

        constexpr auto capacity = 2 * RecordHeader::serialized_size + 10;
        constexpr std::array<std::uint64_t, 2> sizes{
            RingHeader::serialized_size + capacity, RingBuffer::minimum_size + 4
        };


        class CollectionCrashTest : public ::testing::Test {

        protected:

            Memory memory = Memory(*RingBuffers::required_size(sizes));
            RingBuffers rings{memory};

            void SetUp() override
            {
                ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
            }


            void check(
                Blob before,
                const History& history,
                counter_t floor,
                bool protected_ring
            )
            {
                ASSERT_FALSE(history.empty());

                replay_crashes(before, history, [&](Blob snapshot, std::size_t step) {
                    SCOPED_TRACE(step);
                    Memory copy(snapshot.begin(), snapshot.end());
                    RingBuffers restored{copy};

                    auto minimum = floor;

                    if (const auto value = restored.counter())
                        minimum = std::max(minimum, *value);

                    for (auto side : {0, 1}) {
                        const auto bytes = storage::state_bytes(snapshot, side);

                        if (read_at<std::uint32_t>(bytes, 24) == crc32(bytes.first(24)))
                            minimum = std::max(minimum, read_at<counter_t>(bytes, 16));
                    }

                    const auto repaired = restored.repair();
                    ASSERT_TRUE(repaired);
                    ASSERT_EQ(restored.metadata(), fixture::metadata);
                    ASSERT_GE(repaired.counter, minimum);
                    ASSERT_EQ(restored.validate(), RingError::none);

                    for (std::size_t index = 0; index < sizes.size(); ++index) {
                        const auto reader = restored.buffer(index);
                        ASSERT_TRUE(reader);
                        counter_t previous{};
                        std::uint64_t count{};
                        auto current = reader->begin();
                        const auto finish = reader->end();

                        for (; current != finish; ++current) {
                            const auto record = *current;
                            ASSERT_TRUE(check_integrity(record));
                            ASSERT_GT(record.counter(), previous);
                            previous = record.counter();
                            ++count;
                        }

                        ASSERT_EQ(current.error(), RingError::none);
                        ASSERT_EQ(count, reader->count());
                        ASSERT_LE(previous, repaired.counter);
                    }

                    const auto healthy = copy;
                    ASSERT_TRUE(restored.repair());
                    ASSERT_EQ(copy, healthy);

                    const auto written = restored.write(0, {.message = "next"});
                    ASSERT_TRUE(written);
                    ASSERT_EQ(written.counter, repaired.counter + 1);
                    ASSERT_EQ(restored.validate(), RingError::none);

                    if (protected_ring) {
                        ASSERT_TRUE(std::ranges::equal(fixture::ring(before, sizes, 1),
                                                      fixture::ring(Blob{copy}, sizes, 1)));
                        const auto last = restored.buffer(1)->last();
                        ASSERT_TRUE(last);
                        EXPECT_EQ(last->record.message(), "safe");
                    }
                });
            }


            void interrupt_write(std::string_view text, bool protected_ring)
            {
                const auto before = memory;
                const auto floor = rings.counter();
                ASSERT_TRUE(floor);

                const auto history = capture(memory, [&] {
                    ASSERT_TRUE(rings.write(0, {.message = text}));
                });

                check(before, history, *floor, protected_ring);
            }
        };

    } // namespace


    TEST_F(CollectionCrashTest, AdvancingGlobalCounterSurvivesInterruptedPublication)
    {
        ASSERT_TRUE(rings.write(1, {.message = "safe"}));
        const auto before = memory;
        const auto history = capture(memory, [&] {
            ASSERT_EQ(rings.advance_counter(1000), RingError::none);
        });
        check(before, history, 1, true);
        EXPECT_EQ(rings.counter(), 1000u);
        const auto saved = memory;
        EXPECT_EQ(rings.advance_counter(10), RingError::none);
        EXPECT_EQ(memory, saved);
        EXPECT_EQ(rings.write(0, {}).counter, 1001u);
    }

    TEST_F(CollectionCrashTest, NavigationSkipsPayloadCrc)
    {
        ASSERT_TRUE(rings.write(0, {.message = "first"}));
        ASSERT_TRUE(rings.write(0, {.message = "last"}));
        const auto reader = rings.buffer(0);
        ASSERT_TRUE(reader);

        // Track only the data region. State and descriptor CRCs are expected.
        watched = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 0));
        payload_checks = 0;
        EXPECT_EQ(std::ranges::distance(reader->oldest_first()), 2);
        EXPECT_EQ(std::ranges::distance(reader->newest_first()), 2);
        EXPECT_EQ(std::ranges::distance(reader->after(1)), 1);
        EXPECT_TRUE(reader->find_after(1));
        EXPECT_TRUE(reader->from_end(1));
        const auto first = reader->first();
        const auto last = reader->last();
        EXPECT_TRUE(first && reader->next(*first));
        EXPECT_TRUE(last && reader->prev(*last));
        EXPECT_EQ((*reader->rbegin()).message(), "last");
        std::array<std::byte, capacity> output{};
        const auto copied = reader->copy_after(0, output);
        EXPECT_TRUE(copied);
        EXPECT_EQ(copied.records, 2u);
        EXPECT_EQ(std::ranges::distance(RecordBatch{Blob{output}.first(copied.bytes)}), 2);
        EXPECT_TRUE(reader->copy_after(1, output));
        EXPECT_EQ(payload_checks, 0u);

        EXPECT_TRUE(first && check_integrity(first->record));
        EXPECT_EQ(payload_checks, 1u);
        EXPECT_EQ(rings.validate(), RingError::none);
        EXPECT_EQ(payload_checks, 3u);
        watched = {};
    }


    TEST(CollectionCopyTest, SnapshotUsesOnlyPhysicalSpansAndDefersPayloadChecks)
    {
        constexpr auto length = RecordHeader::serialized_size;
        constexpr std::array<std::uint64_t, 1> partition{RingHeader::serialized_size + 6 * length + 11};
        Memory memory(*RingBuffers::required_size(partition));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(partition, fixture::metadata), RingError::none);
        const auto reader = *rings.buffer(0);
        Memory output(reader.capacity());
        auto data = fixture::records(fixture::ring(MutableBlob{memory}, partition, 0));
        for (int i = 0; i < 8; ++i)
            ASSERT_TRUE(rings.write(0, {}));
        data[4 * length + RecordHeader::Layout::offset<&RecordHeader::crc>()] ^= std::byte{1};
        ASSERT_TRUE(rings.repair());

        const auto check = [&](ReadCursor saved, std::size_t runs, std::size_t checks) {
            SnapshotResult result;
            const auto before = iterator_seeks;
            watched = data;
            payload_checks = 0;
            const auto writes = capture(output, [&] { result = reader.snapshot_after(saved, output); });
            EXPECT_EQ(iterator_seeks, before);
            EXPECT_EQ(payload_checks, 0u);
            EXPECT_EQ(store_count(), runs);
            EXPECT_EQ(writes.size(), result.bytes);
            watched = output;
            EXPECT_TRUE(result);
            EXPECT_EQ(result.snapshot.validate(), RingError::none);
            EXPECT_EQ(payload_checks, checks);
            EXPECT_EQ(std::ranges::distance(result.snapshot.rbegin(), result.snapshot.rend()), result.snapshot.size());
            EXPECT_EQ(payload_checks, checks);
            watched = {};
        };
        check({}, 2, 5);
        check({4, 3 * length}, 2, 4);
        check({7, 0}, 1, 2);
        check({8, length}, 0, 0);
    }


    TEST(CollectionCopyTest, OneStorePerPhysicalRun)
    {
        constexpr auto length = RecordHeader::serialized_size;
        constexpr std::array<std::uint64_t, 1> partition{RingHeader::serialized_size + 6 * length};
        Memory memory(*RingBuffers::required_size(partition));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(partition, fixture::metadata), RingError::none);
        const auto reader = *rings.buffer(0);
        Memory output(reader.capacity());
        const auto check = [&](counter_t cursor, std::size_t records, std::size_t runs) {
            SCOPED_TRACE(cursor);
            CopyResult result;
            const auto before = iterator_seeks;
            const auto writes = capture(output, [&] { result = reader.copy_after(cursor, output); });
            const auto visits = iterator_seeks - before;
            ASSERT_TRUE(result);
            EXPECT_EQ(result.records, records);
            EXPECT_EQ(result.bytes, records * length);
            EXPECT_EQ(writes.size(), result.bytes);
            EXPECT_EQ(store_count(), runs);
            EXPECT_FALSE(result.more);
            if (runs <= 2) {
                // One visit per unread record plus at most the cursor boundary.
                EXPECT_LE(visits, records + 1);
            }
            const RecordBatch batch{Blob{output}.first(result.bytes)};
            EXPECT_EQ(batch.validate(), RingError::none);
            EXPECT_TRUE(std::ranges::equal(batch, reader.after(cursor), std::ranges::equal,
                                          &Record::raw, &Record::raw));
        };

        for (int i = 0; i < 6; ++i)
            ASSERT_TRUE(rings.write(0, {}));
        check(0, 6, 1);
        check(2, 4, 1);
        check(6, 0, 0);

        ASSERT_TRUE(rings.write(0, {}));
        ASSERT_TRUE(rings.write(0, {}));
        check(0, 6, 2);
        check(3, 5, 2);
        check(6, 2, 1);

        // A damaged record between 3 and 5 leaves a hole after repair.
        auto data = fixture::records(fixture::ring(MutableBlob{memory}, partition, 0));
        data[3 * length + RecordHeader::Layout::offset<&RecordHeader::crc>()] ^= std::byte{1};
        ASSERT_TRUE(rings.repair());
        check(0, 5, 3);
        check(1, 5, 3);
        check(3, 4, 2);
    }


    TEST(CollectionCopyTest, CachedPositionSkipsBacklogAndStopsAtRecordLimit)
    {
        constexpr auto length = RecordHeader::serialized_size;
        constexpr std::array<std::uint64_t, 1> partition{RingHeader::serialized_size + 128 * length};
        Memory memory(*RingBuffers::required_size(partition));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(partition, fixture::metadata), RingError::none);
        const auto reader = *rings.buffer(0);
        for (int i = 0; i < 127; ++i)
            ASSERT_TRUE(rings.write(0, {}));
        const auto checkpoint = reader.rbegin().cursor();
        for (int i = 0; i < 64; ++i)
            ASSERT_TRUE(rings.write(0, {}));

        Memory output(reader.capacity());
        const auto before = iterator_seeks;
        watched = fixture::records(fixture::ring(MutableBlob{memory}, partition, 0));
        payload_checks = 0;
        CopyResult result;
        const auto writes = capture(output, [&] { result = reader.copy_after(checkpoint, output, 3); });
        watched = {};
        EXPECT_EQ(payload_checks, 0u);
        EXPECT_LE(iterator_seeks - before, 5u); // Head, checkpoint and three copied records.
        ASSERT_TRUE(result);
        EXPECT_EQ(result.records, 3u);
        EXPECT_EQ(result.cursor, (ReadCursor{130, length}));
        EXPECT_TRUE(result.more);
        EXPECT_EQ(writes.size(), 3 * length);
        EXPECT_EQ(store_count(), 2u);
        EXPECT_EQ(reader.unread_count(result.cursor), 61u);
        const auto next = capture(output, [&] { result = reader.copy_after(result.cursor, output, 3); });
        EXPECT_EQ(next.size(), 3 * length);
        EXPECT_EQ(store_count(), 1u);
        EXPECT_EQ(result.last_counter, 133u);
    }


    TEST(CollectionCopyTest, InterruptedRepairNeverResumesInsideDiscardedChain)
    {
        constexpr auto length = RecordHeader::serialized_size;
        constexpr std::array<std::uint64_t, 1> partition{RingHeader::serialized_size + 7 * length};
        Memory memory(*RingBuffers::required_size(partition));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(partition, fixture::metadata), RingError::none);
        for (int i = 0; i < 7; ++i)
            ASSERT_TRUE(rings.write(0, {}));
        const ReadCursor saved{3, 2 * length};
        auto data = fixture::records(fixture::ring(MutableBlob{memory}, partition, 0));
        for (auto index : {1u, 2u, 3u})
            data[index * length + RecordHeader::Layout::offset<&RecordHeader::crc>()] ^= std::byte{1};
        const auto before = memory;
        const auto writes = capture(memory, [&] { ASSERT_TRUE(rings.repair()); });
        ASSERT_FALSE(writes.empty());
        replay_crashes(before, writes, [&](Blob snapshot, std::size_t step) {
            SCOPED_TRACE(step);
            Memory copy(snapshot.begin(), snapshot.end());
            RingBuffers restored{copy};
            ASSERT_TRUE(restored.repair());
            ASSERT_EQ(restored.validate(), RingError::none);
            const auto reader = restored.buffer(0);
            ASSERT_TRUE(reader);
            ASSERT_EQ(reader->count(), 4u);
            ASSERT_EQ(reader->unread_count(saved), 3u);
            std::array<std::byte, length> output{};
            const auto page = reader->copy_after(saved, output, 1);
            ASSERT_TRUE(page);
            EXPECT_EQ(page.cursor, (ReadCursor{5, 4 * length}));
            EXPECT_EQ(RecordBatch{output}.validate(), RingError::none);
        });
    }


    TEST(CollectionCopyTest, TwoRunsSeparatedByHoleAtExactCapacity)
    {
        constexpr auto length = RecordHeader::serialized_size;
        constexpr std::array<std::uint64_t, 1> partition{RingHeader::serialized_size + 7 * length};
        Memory memory(*RingBuffers::required_size(partition));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(partition, fixture::metadata), RingError::none);
        ASSERT_TRUE(rings.write(0, {.message = "cursor"}));
        ASSERT_TRUE(rings.write(0, {.message = "ab"}));
        ASSERT_TRUE(rings.write(0, {.message = "c"}));
        const auto victim = rings.write(0, {.message = "discard"});
        ASSERT_TRUE(victim);
        ASSERT_TRUE(rings.write(0, {.message = "def"}));
        ASSERT_TRUE(rings.write(0, {.message = "ghij"}));

        const auto reader = *rings.buffer(0);
        auto data = fixture::records(fixture::ring(MutableBlob{memory}, partition, 0));
        data[victim.offset + length] ^= std::byte{1};
        ASSERT_TRUE(rings.repair());
        const auto original = memory;
        Memory output(4 * length + 10);
        CopyResult result;
        const auto before = iterator_seeks;
        const auto writes = capture(output, [&] { result = reader.copy_after(1, output); });
        ASSERT_TRUE(result);
        EXPECT_EQ(iterator_seeks - before, 5u);
        EXPECT_EQ(store_count(), 2u);
        EXPECT_EQ(writes.size(), output.size());
        EXPECT_EQ(result.bytes, output.size());
        EXPECT_EQ(result.records, 4u);
        EXPECT_EQ(result.last_counter, 6u);
        EXPECT_FALSE(result.more);
        EXPECT_TRUE(std::ranges::equal(RecordBatch{output}, reader.after(1), std::ranges::equal,
                                      &Record::raw, &Record::raw));

        // A short destination must contain the earliest complete records.
        std::ranges::fill(output, std::byte{0xA5});
        result = reader.copy_after(1, MutableBlob{output}.first(output.size() - 1));
        ASSERT_TRUE(result);
        EXPECT_TRUE(result.more);
        EXPECT_EQ(result.records, 3u);
        EXPECT_EQ(result.last_counter, 5u);
        ASSERT_EQ(result.bytes, 3 * length + 6);
        EXPECT_EQ(output[result.bytes], std::byte{0xA5});
        EXPECT_TRUE(std::ranges::equal(RecordBatch{Blob{output}.first(result.bytes)},
                                       reader.after(1) | std::views::take(3),
                                       std::ranges::equal, &Record::raw, &Record::raw));
        EXPECT_EQ(memory, original);

        // Both runs have been discovered when the cursor record fails.
        data.front() ^= std::byte{1};
        const auto untouched = output;
        result = reader.copy_after(1, output);
        EXPECT_EQ(result.error, RingError::corrupted_record);
        EXPECT_EQ(result.bytes, 0u);
        EXPECT_EQ(result.records, 0u);
        EXPECT_EQ(output, untouched);
    }


    TEST_F(CollectionCrashTest, ReservationAppendWrapAndEviction)
    {
        interrupt_write("one", false);
        ASSERT_TRUE(rings.write(1, {.message = "safe"}));
        interrupt_write("two", true);
        interrupt_write("three", true);
        interrupt_write("large event", true);
    }


    TEST_F(CollectionCrashTest, RestoreGlobalAndLocal)
    {
        ASSERT_TRUE(rings.write(1, {.message = "safe"}));
        ASSERT_TRUE(rings.write(0, {.message = "event"}));

        fixture::erase_counters(memory);
        storage::table(MutableBlob{memory}, sizes.size(), 0).front() ^= std::byte{1};
        fixture::records(fixture::ring(MutableBlob{memory}, sizes, 0))[8] ^= std::byte{1};

        const auto before = memory;
        const auto history = capture(memory, [&] {
            ASSERT_TRUE(rings.repair());
        });

        check(before, history, 2, true);
    }


    TEST_F(CollectionCrashTest, InterruptedRepairAfterInterruptedWrite)
    {
        ASSERT_TRUE(rings.write(1, {.message = "safe"}));
        ASSERT_TRUE(rings.write(0, {.message = "old"}));

        const auto before = memory;
        const auto writes = capture(memory, [&] {
            ASSERT_TRUE(rings.write(0, {.message = "new"}));
        });

        // Last byte before completion of the individual state publication.
        ASSERT_GT(writes.size(), RingState::serialized_size);
        std::copy(before.begin(), before.end(), memory.begin());

        for (std::size_t step = 0; step + 1 < writes.size(); ++step)
            memory[writes[step].offset] = writes[step].value;

        const auto interrupted = memory;
        const auto repair = capture(memory, [&] {
            ASSERT_TRUE(rings.repair());
        });

        check(interrupted, repair, 3, true);
    }


    TEST_F(CollectionCrashTest, ClockUpdateAndInterruptedMetadataRepair)
    {
        ASSERT_TRUE(rings.write(0, {.message = "stable"}));
        const auto before = memory;
        auto updated = fixture::metadata;
        updated.clock = {{7, 8}, 200, 12345, 987, 3};
        const auto history = capture(memory, [&] {
            ASSERT_EQ(rings.update_clock(updated.clock), RingError::none);
        });
        ASSERT_EQ(history.size(), 2 * storage::metadata_size);

        const auto verify = [&](Blob snapshot, const StorageMetadata& expected) {
            Memory bytes(snapshot.begin(), snapshot.end());
            RingBuffers restored{bytes};
            ASSERT_TRUE(restored.repair());
            ASSERT_EQ(restored.metadata(), expected);
            ASSERT_EQ(restored.counter(), 1u);
            ASSERT_EQ(restored.validate(), RingError::none);
            EXPECT_EQ(restored.buffer(0)->first()->record.message(), "stable");
        };

        replay_crashes(before, history, [&](Blob snapshot, std::size_t step) {
            SCOPED_TRACE(step);
            // The first complete, CRC-valid generation is the commit point.
            const auto first = storage::metadata_bytes(snapshot, 0);
            const auto next = storage::metadata_bytes(Blob{memory}, 0);
            verify(snapshot, std::ranges::equal(first, next) ? updated : fixture::metadata);
            if (step != storage::metadata_size)
                return;

            Memory mixed(snapshot.begin(), snapshot.end());
            RingBuffers interrupted{mixed};
            EXPECT_FALSE(interrupted.metadata());
            EXPECT_FALSE(interrupted.write(0, {}));
            const auto repair = capture(mixed, [&] { ASSERT_TRUE(interrupted.repair().metadata_restored); });
            ASSERT_EQ(repair.size(), storage::metadata_size);
            replay_crashes(snapshot, repair, [&](Blob image, std::size_t retry) {
                SCOPED_TRACE(retry);
                verify(image, updated);
            });
        });
    }

    TEST_F(CollectionCrashTest, ReformatNeverAttachesOldRecordsToNewIdentity)
    {
        ASSERT_TRUE(rings.write(0, {.message = "old"}));
        const auto before = memory;
        auto next = fixture::metadata;
        next.storage_uuid = {77, 88};
        const auto history = capture(memory, [&] {
            ASSERT_EQ(rings.initialize(sizes, next), RingError::none);
        });
        ASSERT_FALSE(history.empty());
        replay_crashes(before, history, [&](Blob snapshot, std::size_t step) {
            SCOPED_TRACE(step);
            Memory bytes(snapshot.begin(), snapshot.end());
            RingBuffers restored{bytes};
            const auto result = restored.repair(sizes);
            if (!result) {
                EXPECT_TRUE(result.error == RingError::metadata_lost ||
                            result.error == RingError::invalid_configuration);
                EXPECT_TRUE(std::ranges::equal(bytes, snapshot));
                return;
            }
            ASSERT_EQ(restored.validate(), RingError::none);
            if (restored.metadata() == fixture::metadata) {
                EXPECT_EQ(restored.total_count(), 1u);
                EXPECT_EQ(restored.counter(), 1u);
            } else {
                EXPECT_EQ(restored.metadata(), next);
                EXPECT_EQ(restored.total_count(), 0u);
                EXPECT_EQ(restored.counter(), 0u);
            }
        });
    }


    TEST_F(CollectionCrashTest, TornRepairOfWholeFrontEdge)
    {
        constexpr SeverityMapping mapping{0, 0, 0, 0, 0, 1, 1, 1};
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata, mapping), RingError::none);
        ASSERT_TRUE(rings.write({.severity = Severity::error, .message = "one"}));
        ASSERT_TRUE(rings.write_system({.message = "safe"}));
        ASSERT_TRUE(rings.write({.severity = Severity::warning, .message = "two"}));
        std::fill_n(memory.begin(), storage::data_offset(sizes.size()) + RingState::serialized_size,
                    std::byte{0xCC});
        const auto damaged = memory;
        const auto history = capture(memory, [&] { ASSERT_TRUE(rings.repair()); });
        ASSERT_FALSE(history.empty());
        replay_crashes(damaged, history, [&](Blob image, std::size_t step) {
            SCOPED_TRACE(step);
            Memory bytes(image.begin(), image.end());
            RingBuffers restored{bytes};
            ASSERT_TRUE(restored.repair());
            ASSERT_EQ(restored.validate(), RingError::none);
            EXPECT_EQ(restored.metadata(), fixture::metadata);
            EXPECT_EQ(restored.total_count(), 3u);
            EXPECT_EQ(restored.buffer(0)->first()->record.message(), "one");
            EXPECT_EQ(restored.buffer(0)->last()->record.message(), "two");
            EXPECT_EQ(restored.buffer(1)->last()->record.message(), "safe");
            EXPECT_EQ(restored.severity_mapping(), mapping);
            EXPECT_EQ(restored.buffer(0)->first()->record.severity(), Severity::error);
            EXPECT_EQ(restored.buffer(0)->last()->record.severity(), Severity::warning);
            EXPECT_EQ(restored.buffer(1)->last()->record.severity(), Severity::system);
            EXPECT_EQ(restored.write(0, {}).counter, 4u);
            ASSERT_EQ(restored.write({.severity = Severity::fatal}).counter, 5u);
            EXPECT_EQ(restored.buffer(1)->last()->record.severity(), Severity::fatal);
        });
    }


} // namespace logweaver::impl
