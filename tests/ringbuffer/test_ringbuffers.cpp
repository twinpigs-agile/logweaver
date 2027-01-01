// File: tests/ringbuffer/test_ringbuffers.cpp
// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include "storage_fixture.hpp"

#include "../../src/ringbuffer/ringbuffers.hpp"
#include "../../src/platform/storageextent.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <limits>
#include <random>
#include <ranges>
#include <string>
#include <vector>


namespace logweaver::impl {

    namespace {

        using Memory = std::vector<std::byte>;
        using Counters = std::vector<counter_t>;

        constexpr auto minimum = RingBuffer::minimum_size;
        constexpr auto header = RingHeader::serialized_size;
        constexpr auto stride = RecordHeader::serialized_size;
        constexpr auto maximum = std::numeric_limits<counter_t>::max();

        static_assert(sizeof(RingBuffers) == sizeof(MutableBlob));


        template<std::ranges::input_range Range>
        Counters collect(Range&& range)
        {
            Counters result;

            for (const auto& record : range)
                result.push_back(record.counter());

            return result;
        }

        // Only the copied interval and expected counters are available here.
        void check_fragment(Blob bytes, std::span<const counter_t> expected)
        {
            ASSERT_FALSE(expected.empty());
            std::size_t offset{};
            offset_t incoming{};
            for (std::size_t i = 0; i < expected.size(); ++i) {
                const auto record = read_record(bytes.subspan(offset));
                ASSERT_TRUE(record);
                ASSERT_TRUE(check_integrity(*record));
                EXPECT_EQ(record->counter(), expected[i]);
                if (i)
                    EXPECT_EQ(record->prev(), incoming);
                if (i + 1 == expected.size()) {
                    EXPECT_EQ(offset + record->size(), bytes.size());
                    break;
                }

                incoming = record->next();
                ASSERT_GE(incoming, record->size());
                ASSERT_LT(incoming, bytes.size() - offset);
                offset += incoming;
            }

            for (auto counter : expected | std::views::reverse) {
                const auto record = read_record(bytes.subspan(offset));
                ASSERT_TRUE(record);
                EXPECT_EQ(record->counter(), counter);
                if (counter == expected.front())
                    break;
                ASSERT_GT(record->prev(), 0u);
                ASSERT_LE(record->prev(), offset);
                offset -= record->prev();
            }
            EXPECT_EQ(offset, 0u);
        }


        // A standard adaptor can attempt to dereference a failed base iterator
        // before its next sentinel comparison. Check the intact prefix as well
        // as the error so a spurious record or a nonterminating loop fails.
        template<std::ranges::input_range Range>
        void expect_interrupted(Range&& range, const Counters& expected)
        {
            Counters seen;
            try {
                for (const auto& record : range) {
                    ASSERT_LT(seen.size(), expected.size());
                    ASSERT_TRUE(check_integrity(record));
                    seen.push_back(record.counter());
                }
                FAIL() << "Adaptor exhausted without reporting its unreachable endpoint";
            } catch (RingError error) {
                EXPECT_NE(error, RingError::none);
            }
            EXPECT_EQ(seen, expected);
        }


        class CollectionTest : public ::testing::Test {

        protected:

            static constexpr std::array<std::uint64_t, 5> sizes{
                minimum, header + 2 * stride, header + 3 * stride, header + 4 * stride, header + 5 * stride
            };

            static constexpr SeverityMapping mapping{2, 2, 3, 3, 1, 4, 4, 4};
            static constexpr auto mapping_offset = storage::Config::Layout::offset<&storage::Config::mapping>();

            Memory memory = Memory(*RingBuffers::required_size(sizes));
            RingBuffers rings{memory};


            void SetUp() override
            {
                ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
            }
        };

    } // namespace


    TEST(CollectionConfigTest, CompleteWindowFitsNativeAndNarrowerLimits)
    {
        constexpr auto overhead = storage::overhead(2);
        constexpr auto narrow = static_cast<std::size_t>(INT32_MAX);
        EXPECT_LE(maximum_storage_size, static_cast<std::uintmax_t>(PTRDIFF_MAX));
        EXPECT_LE(maximum_storage_size, static_cast<std::uintmax_t>(INT64_MAX));
        for (const auto limit : {narrow, maximum_storage_size}) {
            Counters sizes{minimum, limit - overhead - minimum};
            EXPECT_EQ(RingBuffers::required_size(sizes, limit), limit);
            ++sizes.back();
            EXPECT_FALSE(RingBuffers::required_size(sizes, limit));
            EXPECT_EQ(RingBuffers::required_size(sizes).has_value(), limit < maximum_storage_size);
        }
        EXPECT_FALSE(RingBuffers::required_size(Counters{minimum, minimum}, overhead + 2 * minimum - 1));
    }


    TEST(CollectionConfigTest, RejectBeforeMutation)
    {
        Memory memory(500, std::byte{0xAB});
        const auto original = memory;
        RingBuffers rings{memory};

        for (const Counters& sizes : {Counters{}, Counters{0}, Counters{minimum - 1},
                                      Counters{minimum, maximum}, Counters{maximum}}) {
            EXPECT_FALSE(RingBuffers::required_size(sizes));
            EXPECT_EQ(rings.initialize(sizes, fixture::metadata), RingError::invalid_configuration);
            EXPECT_EQ(memory, original);
        }

        EXPECT_EQ(rings.initialize(Counters{501}, fixture::metadata), RingError::buffer_too_small);
        EXPECT_EQ(memory, original);
    }


    TEST(CollectionConfigTest, CACHE_A_B_C_D_E_F_H_I_K_P_ScheduledTransitions)
    {
        using namespace platform;
        constexpr std::uint64_t change = 8347 * second_ns;
        constexpr std::uint64_t back = 13219 * second_ns;
        int probes{};
        auto provider = [&](std::int64_t s) noexcept -> std::int16_t {
            ++probes;
            return s < 8347 ? 330 : s < 13219 ? 360 : 330;
        };
        auto schedule = prepare_offsets(8000, provider);
        ASSERT_TRUE(schedule.valid());
        EXPECT_EQ(schedule.count, 3);
        EXPECT_EQ(schedule.edges[1], change);
        EXPECT_EQ(schedule.edges[2], back);
        EXPECT_GE(schedule.edges[3], (8000+86400) * second_ns);
        probes = 0;
        EXPECT_EQ(prepare_offsets(8060, provider, schedule), schedule);
        EXPECT_LE(probes, 7);

        const Counters sizes{header + 16 * stride};
        Memory memory(*RingBuffers::required_size(sizes));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
        rings.publish_offsets(schedule);
        const auto write = [&](std::uint64_t instant, int minutes) {
            LogEntry entry{.monotonic_ns = instant - fixture::metadata.clock.time_base};
            ASSERT_TRUE(rings.write_current(entry));
            EXPECT_EQ(entry.utc_offset_minutes, minutes);
            EXPECT_EQ(rings.buffer(0)->last()->record.utc_offset_minutes(), minutes);
        };
        write(change-1, 330);
        write(change, 360);
        write(change+1, 360);
        write(back-1, 360);
        write(back, 330);
        write(back+1, 330);
        write(schedule.edges[3]-1, 330);
        write(schedule.edges[3], unknown_offset);
        write(change-1, 330);
        write(schedule.edges[0]-1, unknown_offset);
        write(schedule.edges[0], 330);
        write(5000000 * second_ns, unknown_offset);
        LogEntry overflow{.monotonic_ns = maximum};
        ASSERT_TRUE(rings.write_current(overflow));
        EXPECT_EQ(overflow.utc_offset_minutes, unknown_offset);
        EXPECT_EQ(rings.validate(), RingError::none);
    }


    TEST(CollectionConfigTest, CACHE_G_J_M_O_R_IndependentScheduleIntegrity)
    {
        using namespace platform;
        const Counters sizes{header + 8 * (stride + 1)};
        Memory memory(*RingBuffers::required_size(sizes));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
        LogEntry event{.monotonic_ns=42, .message="x"};
        ASSERT_TRUE(rings.write_current(event));
        EXPECT_EQ(event.utc_offset_minutes, unknown_offset);
        const auto clean = memory;
        const OffsetSchedule known{{0,2000}, {-300}, 1};
        rings.publish_offsets(known);
        auto bytes = storage::schedule_bytes(MutableBlob{memory});
        auto unchanged = memory;
        std::ranges::copy(storage::schedule_bytes(Blob{clean}), storage::schedule_bytes(MutableBlob{unchanged}).begin());
        EXPECT_EQ(unchanged, clean);
        ASSERT_TRUE(rings.write_current(event));
        EXPECT_EQ(event.utc_offset_minutes, -300);
        bytes[3] ^= std::byte{1};
        EXPECT_EQ(rings.validate(), RingError::none);
        ASSERT_TRUE(rings.write_current(event));
        EXPECT_EQ(event.utc_offset_minutes, unknown_offset);
        for (const auto invalid : {OffsetSchedule{{0,10,9},{0,0},2}, OffsetSchedule{{0,2000},{1440},1},
                                   OffsetSchedule{{0,2000},{0},4}}) {
            rings.publish_offsets(invalid);
            EXPECT_FALSE(rings.offsets().valid());
        }
        auto region = fixture::ring(MutableBlob{memory}, sizes, 0);
        fixture::erase_states(region, std::byte{0xff});
        ASSERT_TRUE(rings.repair(sizes));
        rings.publish_offsets({{0,2000},{345},1});
        ASSERT_TRUE(rings.write_current(event));
        EXPECT_EQ(event.utc_offset_minutes, 345);
        Memory copy(memory.size());
        auto result = rings.buffer(0)->snapshot_after({}, copy);
        ASSERT_TRUE(result);
        ASSERT_EQ(result.snapshot.validate(), RingError::none);
        const std::array<int,4> expected{unknown_offset,-300,unknown_offset,345};
        ASSERT_EQ(result.snapshot.size(),expected.size());
        for (auto record : result.snapshot) {
            EXPECT_EQ(record.utc_offset_minutes(), expected[record.counter()-1]);
            EXPECT_EQ(record.message(),"x");
        }
        EXPECT_EQ(offset_from_seconds(61),unknown_offset);
        EXPECT_EQ(offset_from_seconds(86400),unknown_offset);
        EXPECT_FALSE(prepare_offsets(100, [](auto) { return unknown_offset; }).valid());
        EXPECT_FALSE(prepare_offsets(100, [](auto t) { return std::int16_t((t/1200)%2); }).valid());
    }


    TEST(CollectionConfigTest, FixedEdgesAndMinimumPartitionThresholds)
    {
        constexpr auto edges = 2 * storage::fixed_size;
        constexpr auto required = storage::overhead(1) + minimum;
        static_assert(edges == 456 && minimum == 223 && required == 763);
        std::array<std::byte, edges - 1> short_edges{};
        std::array<std::byte, edges> empty_edges{};
        std::array<std::byte, required - 1> short_partition{};
        std::array<std::byte, required> exact{};
        const std::array<std::uint64_t, 1> sizes{minimum};

        const auto before_short = short_edges;
        const auto before_empty = empty_edges;
        const auto before_partition = short_partition;
        EXPECT_EQ(RingBuffers{short_edges}.validate(), RingError::buffer_too_small);
        EXPECT_EQ(short_edges, before_short);
        EXPECT_EQ(RingBuffers{empty_edges}.validate(), RingError::configuration_lost);
        EXPECT_EQ(empty_edges, before_empty);
        EXPECT_EQ(RingBuffers{short_partition}.initialize(sizes, fixture::metadata), RingError::buffer_too_small);
        EXPECT_EQ(short_partition, before_partition);

        RingBuffers rings{exact};
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
        EXPECT_EQ(rings.validate(), RingError::none);
        EXPECT_EQ(rings.size(), 1u);
        EXPECT_EQ(rings.total_count(), 0u);
        EXPECT_EQ(rings.counter(), 0u);
    }


    TEST(CollectionConfigTest, FinalDescriptorExceedsPartitionByOneByte)
    {
        constexpr std::array<std::uint64_t, 2> sizes{minimum + 1, minimum + 1};
        Memory memory(*RingBuffers::required_size(sizes));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
        ASSERT_TRUE(rings.write(0, {.message = "A"}));
        ASSERT_TRUE(rings.write(1, {.message = "B"}));
        ASSERT_EQ(rings.validate(), RingError::none);
        const auto original = memory;

        for (auto side : {0, 1}) {
            auto descriptor = storage::table(MutableBlob{memory}, sizes.size(), side).last(storage::descriptor_size);
            write_at(descriptor, storage::Descriptor::Layout::offset<&storage::Descriptor::size>(), sizes.back() + 1);
            fixture::checksum<storage::Descriptor>(descriptor);
        }
        const auto before = memory;
        ASSERT_EQ(rings.metadata(), fixture::metadata);
        ASSERT_EQ(rings.counter(), 2u);
        EXPECT_FALSE(rings.buffer(1));
        EXPECT_EQ(memory, before);
        EXPECT_EQ(rings.write(1, {.message = "C"}).error, RingError::recovery_required);
        EXPECT_EQ(rings.counter(), 2u);
        EXPECT_EQ(memory, before);
        for (auto index : {0u, 1u})
            EXPECT_TRUE(std::ranges::equal(fixture::ring(Blob{memory}, sizes, index),
                                           fixture::ring(Blob{original}, sizes, index)));
        EXPECT_TRUE(std::ranges::equal(storage::table(Blob{memory}, sizes.size(), 1),
                                       storage::table(Blob{before}, sizes.size(), 1)));
    }


    TEST(CollectionConfigTest, MinimumUnalignedAndRelocated)
    {
        const Counters sizes{minimum};
        const auto length = *RingBuffers::required_size(sizes);
        ASSERT_EQ(length, storage::overhead(1) + minimum);

        Memory memory(length + 2, std::byte{0x5A});
        auto bytes = MutableBlob{memory}.subspan(1, length);
        RingBuffers rings{bytes};
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
        ASSERT_TRUE(rings.write(0, {}));
        EXPECT_EQ(RingBuffers{bytes}.counter(), 1u);

        Memory copy(bytes.begin(), bytes.end());
        RingBuffers moved{copy};
        EXPECT_EQ(moved.validate(), RingError::none);
        EXPECT_EQ(moved.write(0, {}).counter, 2u);
        EXPECT_EQ(moved.total_count(), 1u);
        EXPECT_EQ(rings.counter(), 1u);
        EXPECT_EQ(memory.front(), std::byte{0x5A});
        EXPECT_EQ(memory.back(), std::byte{0x5A});
    }


    TEST_F(CollectionTest, PreflightAndReadOnlyViews)
    {
        EXPECT_EQ(rings.size(), 5u);
        EXPECT_EQ(rings.total_count(), 0u);
        const auto reader = rings.buffer(0);
        ASSERT_TRUE(reader);
        EXPECT_EQ(reader->begin(), reader->end());
        EXPECT_EQ(reader->crbegin(), reader->crend());
        EXPECT_TRUE(reader->oldest_first().empty());
        EXPECT_TRUE(reader->newest_first().empty());
        EXPECT_TRUE(reader->after(0).empty());
        EXPECT_EQ(std::ranges::distance(*reader), 0);

        for (std::size_t index = 0; index < sizes.size(); ++index) {
            ASSERT_TRUE(rings.buffer(index));
            EXPECT_EQ(rings.buffer(index)->capacity(), sizes[index] - header);
        }

        const auto original = memory;
        EXPECT_FALSE(rings.buffer(5));
        EXPECT_EQ(rings.write(5, {}).error, RingError::invalid_index);
        EXPECT_EQ(rings.write(0, {.message = "x"}).error, RingError::record_too_large);
        EXPECT_EQ(rings.write(4, {.blob = Blob{memory}.subspan(64, 1)}).error,
                  RingError::overlapping_source);
        EXPECT_EQ(rings.write(4, {.blob = Blob{memory}.last(1)}).error,
                  RingError::overlapping_source);
        const std::string invalid(65536, 'x');
        EXPECT_EQ(rings.write(1, {.hostname = invalid}).error, RingError::invalid_entry);
        EXPECT_EQ(rings.counter(), 0u);
        EXPECT_EQ(memory, original);
    }


    TEST_F(CollectionTest, FullSystemRingDeclinesDiagnosticWithoutEviction)
    {
        ASSERT_TRUE(rings.write(0, {}));
        const auto before = memory;
        EXPECT_EQ(rings.write_system({}, false).error, RingError::buffer_too_small);
        EXPECT_EQ(memory, before);

        const auto next = rings.write(0, {});
        ASSERT_TRUE(next);
        EXPECT_EQ(next.counter, 2u);
        EXPECT_EQ(next.evicted, 1u);
        EXPECT_EQ(rings.validate(), RingError::none);
    }


    TEST_F(CollectionTest, CounterGapsWithDecreasingTimestamps)
    {
        constexpr std::array<std::size_t, 9> order{2, 3, 3, 4, 2, 4, 4, 3, 2};

        for (std::size_t index = 0; index < order.size(); ++index) {
            const auto result = rings.write(order[index], {
                .time_base = order.size() - index,
                .monotonic_ns = 2 - index % 3
            });
            ASSERT_TRUE(result);
            EXPECT_EQ(result.counter, index + 1);
        }

        EXPECT_EQ(rings.total_count(), 9u);
        EXPECT_EQ(collect(*rings.buffer(2)), (Counters{1, 5, 9}));
        EXPECT_EQ(collect(*rings.buffer(3)), (Counters{2, 3, 8}));
        EXPECT_EQ(collect(*rings.buffer(4)), (Counters{4, 6, 7}));

        const auto reader = rings.buffer(2);
        ASSERT_TRUE(reader);
        EXPECT_EQ(reader->find_after(2)->record.counter(), 5u);
        EXPECT_EQ(collect(reader->after(2)), (Counters{5, 9}));
        EXPECT_EQ(collect(reader->newest_first()), (Counters{9, 5, 1}));
        EXPECT_EQ(reader->next(*reader->first())->record.counter(), 5u);
        EXPECT_EQ(reader->prev(*reader->last())->record.counter(), 5u);
        EXPECT_EQ(reader->from_end(2)->record.counter(), 1u);
        EXPECT_EQ(rings.validate(), RingError::none);
    }


    TEST_F(CollectionTest, IteratorOperationsAndIdentity)
    {
        static_assert(std::same_as<std::iter_value_t<RingReader::iterator>, Record>);
        static_assert(std::same_as<std::iter_reference_t<RingReader::iterator>, Record>);
        static_assert(std::ranges::common_range<const RingReader>);
        static_assert(std::ranges::borrowed_range<RingReader>);

        RingReader::iterator empty;
        EXPECT_EQ(empty, RingReader::iterator{});

        ASSERT_TRUE(rings.write(0, {}));
        ASSERT_TRUE(rings.write(1, {}));
        const auto single = *rings.buffer(0);
        EXPECT_NE(single.begin(), rings.buffer(1)->begin());
        EXPECT_NE(single.end(), rings.buffer(1)->end());
        EXPECT_EQ(single.begin(), rings.buffer(0)->cbegin());
        EXPECT_EQ(single.end(), rings.buffer(0)->cend());
        EXPECT_EQ(std::ranges::distance(single), 1);
        EXPECT_EQ((*single.crbegin()).counter(), 1u);
        EXPECT_EQ(++single.rbegin(), single.rend());
        EXPECT_EQ(--single.end(), single.begin());
        EXPECT_EQ(++single.begin(), single.end());
        EXPECT_EQ(collect(single.oldest_first()), Counters{1});
        EXPECT_EQ(collect(single.newest_first()), Counters{1});
        EXPECT_EQ(--single.rend(), single.rbegin());

        ASSERT_TRUE(rings.write(1, {}));
        const auto reader = *rings.buffer(1);
        auto current = reader.cbegin();
        const auto copy = current;
        EXPECT_EQ((*(current++)).counter(), 2u);
        EXPECT_EQ((*current).counter(), 3u);
        EXPECT_EQ((*copy).counter(), 2u);
        EXPECT_EQ(++current, reader.cend());
        EXPECT_EQ(current--, reader.end());
        EXPECT_EQ((*(current--)).counter(), 3u);
        EXPECT_EQ(current, copy);

        empty = reader.end();
        EXPECT_EQ((*(--empty)).counter(), 3u);
        EXPECT_EQ(--empty, copy);
        EXPECT_EQ(std::ranges::distance(reader.crbegin(), reader.crend()), 2);

        auto detached = rings.buffer(1)->begin();
        EXPECT_EQ((*(++detached)).counter(), 3u);

        const auto found = std::ranges::find_if(*rings.buffer(1), [](const Record& record) {
            return record.counter() == 2;
        });
        ASSERT_NE(found, reader.end());
        EXPECT_EQ((*found).counter(), 2u);
    }


    TEST_F(CollectionTest, NativeReverseIteratorOperations)
    {
        using Iterator = RingReader::reverse_iterator;
        static_assert(std::same_as<RingReader::BasicIterator<false>, RingReader::iterator>);
        static_assert(std::same_as<RingReader::BasicIterator<true>, Iterator>);
        static_assert(std::same_as<std::iter_reference_t<Iterator>, Record>);
        static_assert(std::same_as<std::iter_value_t<Iterator>, Record>);
        using Range = decltype(std::declval<const RingReader&>().newest_first());
        static_assert(std::same_as<std::ranges::iterator_t<Range>, Iterator>);
        static_assert(std::ranges::borrowed_range<Range>);

        for (int i = 0; i < 3; ++i)
            ASSERT_TRUE(rings.write(2, {}));
        const auto reader = *rings.buffer(2);
        Iterator assigned;
        EXPECT_EQ(assigned, Iterator{});
        auto it = reader.rbegin();
        const auto copy = it;
        assigned = it;
        EXPECT_EQ(assigned, copy);
        EXPECT_EQ(it, assigned);
        EXPECT_EQ(copy, it);
        EXPECT_NE(reader.rend(), rings.buffer(0)->rend());
        EXPECT_EQ((*(it++)).counter(), 3u);
        EXPECT_EQ((*it).counter(), 2u);
        EXPECT_EQ((*copy).counter(), 3u);
        EXPECT_EQ((*++it).counter(), 1u);
        EXPECT_EQ(++it, reader.crend());
        EXPECT_EQ(it--, reader.rend());
        EXPECT_EQ((*(it--)).counter(), 1u);
        EXPECT_EQ((*it).counter(), 2u);
        EXPECT_EQ(--it, reader.crbegin());
        EXPECT_EQ(it.error(), RingError::none);
    }


    TEST_F(CollectionTest, RangesAfterAndAdaptors)
    {
        const Counters expected{1, 4, 8, 12, 20};

        for (counter_t number = 1; number <= 20; ++number) {
            const auto target = std::ranges::find(expected, number) != expected.end();
            ASSERT_TRUE(rings.write(target ? 4 : 0, {.monotonic_ns = 7}));
        }

        const auto reader = *rings.buffer(4);
        static_assert(std::ranges::bidirectional_range<decltype(reader.after(0))>);
        static_assert(std::ranges::common_range<decltype(reader.after(0))>);
        const auto before = memory;
        EXPECT_EQ(collect(reader.after(0)), expected);
        EXPECT_EQ(collect(reader.after(1)), (Counters{4, 8, 12, 20}));
        EXPECT_EQ(collect(reader.after(5)), (Counters{8, 12, 20}));
        EXPECT_EQ(collect(reader.after(12)), Counters{20});
        EXPECT_TRUE(reader.after(20).empty());
        EXPECT_TRUE(reader.after(99).empty());
        EXPECT_TRUE(reader.after(maximum).empty());
        EXPECT_EQ(collect(reader.after(5) | std::views::reverse),
                  (Counters{20, 12, 8}));

        const auto divisible = [](const Record& record) {
            return record.counter() % 4 == 0;
        };

        const auto found = std::ranges::find_if(reader, divisible);
        ASSERT_NE(found, reader.end());
        EXPECT_EQ((*found).counter(), 4u);

        EXPECT_EQ(collect(reader | std::views::reverse |
                          std::views::filter(divisible) | std::views::take(2)),
                  (Counters{20, 12}));
        EXPECT_EQ(collect(reader | std::views::reverse | std::views::take(100)),
                  (Counters{20, 12, 8, 4, 1}));
        EXPECT_EQ(collect(reader.oldest_first()), expected);
        EXPECT_EQ(collect(reader.newest_first()), collect(reader | std::views::reverse));
        EXPECT_EQ(collect(reader.newest_first() | std::views::filter(divisible)),
                  (Counters{20, 12, 8, 4}));
        const auto below_twenty = [](const Record& record) {
            return record.counter() < 20;
        };
        EXPECT_EQ(collect(reader.newest_first() | std::views::filter(below_twenty) | std::views::take(2)),
                  (Counters{12, 8}));
        EXPECT_EQ(collect(reader.newest_first() | std::views::take(2) | std::views::filter(below_twenty)),
                  Counters{12});
        EXPECT_EQ(memory, before);
    }


    TEST_F(CollectionTest, WrappedSubrange)
    {
        for (counter_t number = 1; number <= 7; ++number)
            ASSERT_TRUE(rings.write(4, {}));

        const auto reader = *rings.buffer(4);
        EXPECT_EQ(collect(reader), (Counters{3, 4, 5, 6, 7}));
        EXPECT_EQ(collect(reader.newest_first()), (Counters{7, 6, 5, 4, 3}));
        EXPECT_EQ(collect(reader.after(4) | std::views::reverse), (Counters{7, 6, 5}));
        EXPECT_EQ(collect(reader.after(1)), (Counters{3, 4, 5, 6, 7}));
    }


    TEST(CollectionIteratorTest, LinearizedFragmentsPreserveHolesAndWrapPadding)
    {
        constexpr auto unit = stride + 1;
        constexpr auto padding = 17u;
        const Counters sizes{header + 6 * unit + padding};
        Memory memory(*RingBuffers::required_size(sizes));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
        for (counter_t i = 1; i <= 8; ++i) {
            const auto written = rings.write(0, {.message = "x"});
            ASSERT_TRUE(written);
            EXPECT_EQ(written.offset, ((i - 1) % 6) * unit);
        }
        ASSERT_EQ(rings.validate(), RingError::none);

        // Lose record 4 and both state copies. Repair must recreate the gap
        // from 3 to 5 and the wrap from 6 to 7 without relying on old links.
        auto region = fixture::ring(MutableBlob{memory}, sizes, 0);
        auto data = fixture::records(region);
        data[3 * unit + stride] ^= std::byte{1};
        ASSERT_TRUE(update_next(data.subspan(5 * unit), invalid_offset));
        fixture::erase_states(region);
        ASSERT_TRUE(rings.repair());
        ASSERT_EQ(rings.validate(), RingError::none);

        const auto reader = *rings.buffer(0);
        const Counters expected{3, 5, 6, 7, 8};
        const std::array<std::size_t, 5> offsets{2 * unit, 4 * unit, 5 * unit, 0, unit};
        EXPECT_EQ(collect(reader), expected);
        EXPECT_EQ(collect(reader.newest_first()), (Counters{8, 7, 6, 5, 3}));
        const auto state = RingBuffer{region}.state();
        ASSERT_TRUE(state);
        EXPECT_EQ(state->first, offsets.front());
        EXPECT_EQ(state->last, offsets.back());
        auto it = reader.begin();
        for (std::size_t i = 0; i < offsets.size(); ++i, ++it) {
            ASSERT_NE(it, reader.end());
            EXPECT_EQ(it.cursor(), (ReadCursor{expected[i], offsets[i]}));
            const auto next = offsets[(i + 1) % offsets.size()];
            const auto distance = (data.size() + next - offsets[i]) % data.size();
            EXPECT_EQ((*it).next(), distance);
            const auto successor = read_record(data.subspan(next));
            ASSERT_TRUE(successor);
            EXPECT_EQ(successor->prev(), distance);
        }

        // Copy every chronological subinterval as one or two raw spans.
        const auto original = memory;
        for (std::size_t i = 0; i < offsets.size(); ++i) {
            for (std::size_t j = i; j < offsets.size(); ++j) {
                SCOPED_TRACE(::testing::Message() << i << " through " << j);
                Memory copy;
                auto start = offsets[i];
                if (start > offsets[j]) {
                    copy.insert(copy.end(), data.begin() + start, data.end());
                    start = 0;
                }
                copy.insert(copy.end(), data.begin() + start, data.begin() + offsets[j] + unit);
                check_fragment(copy, std::span{expected}.subspan(i, j - i + 1));
            }
        }

        Memory packed(expected.size() * unit);
        const auto result = reader.copy_after(0, packed);
        ASSERT_TRUE(result);
        EXPECT_EQ(result.bytes, packed.size());
        EXPECT_EQ(result.cursor, (ReadCursor{8, unit}));
        EXPECT_EQ(collect(RecordBatch{packed}), expected);
        for (std::size_t i = 0; i < offsets.size(); ++i)
            EXPECT_TRUE(std::ranges::equal(Blob{packed}.subspan(i * unit, unit), data.subspan(offsets[i], unit)));
        EXPECT_EQ(memory, original);

        // Evict across the hole, then fill it without evicting record 5.
        const auto evict = rings.write(0, {.message = "y"});
        ASSERT_TRUE(evict);
        EXPECT_EQ(evict.evicted, 1u);
        const auto fill = rings.write(0, {.message = "z"});
        ASSERT_TRUE(fill);
        EXPECT_EQ(fill.offset, 3 * unit);
        EXPECT_EQ(fill.evicted, 0u);
        EXPECT_EQ(collect(reader), (Counters{5, 6, 7, 8, 9, 10}));
        EXPECT_EQ(rings.validate(), RingError::none);
    }


    TEST(CollectionIteratorTest, TakeLastHundredFromLongerHistory)
    {
        const Counters sizes{header + 120 * RecordHeader::serialized_size};
        Memory memory(*RingBuffers::required_size(sizes));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);

        for (counter_t counter = 1; counter <= 150; ++counter)
            ASSERT_EQ(rings.write(0, {}).counter, counter);

        const auto reader = *rings.buffer(0);
        counter_t expected = 150;
        for (const auto& record : reader | std::views::reverse | std::views::take(100))
            EXPECT_EQ(record.counter(), expected--);

        EXPECT_EQ(expected, 50u);
        expected = 150;
        for (const auto& record : reader.newest_first() | std::views::take(100))
            EXPECT_EQ(record.counter(), expected--);
        EXPECT_EQ(expected, 50u);
        EXPECT_EQ(reader.count(), 120u);
    }


    TEST_F(CollectionTest, IndependentConsumersResumeAfterEviction)
    {
        ASSERT_TRUE(rings.write(1, {}));
        ASSERT_TRUE(rings.write(4, {}));
        const auto small = *rings.buffer(1);
        const auto large = *rings.buffer(4);
        const auto small_cursor = (*small.rbegin()).counter();
        const auto large_cursor = (*large.rbegin()).counter();

        ASSERT_TRUE(rings.write(1, {}));
        ASSERT_TRUE(rings.write(4, {}));
        ASSERT_TRUE(rings.write(1, {}));
        ASSERT_TRUE(rings.write(1, {}));

        EXPECT_EQ(collect(small.after(small_cursor)), (Counters{5, 6}));
        EXPECT_EQ(collect(large.after(large_cursor)), Counters{4});
        EXPECT_EQ(collect(large.after(large_cursor) | std::views::reverse), Counters{4});
    }


    TEST_F(CollectionTest, BorrowedPayloadSurvivesAdvancement)
    {
        const LogEntry entry{
            .time_base = 100, .monotonic_ns = 7, .pid = 10, .tid = 20,
            .hostname = "host", .process = "app", .tag = "tag",
            .message = "message", .format = "text", .blob = as_blob("data")
        };

        ASSERT_TRUE(rings.write(4, entry));
        ASSERT_TRUE(rings.write(4, {}));
        const auto reader = *rings.buffer(4);
        const auto first = reader.first();
        ASSERT_TRUE(first);
        auto current = reader.begin();
        const auto saved = *current;
        ++current;
        EXPECT_EQ((*current).counter(), 2u);
        EXPECT_EQ(saved.time_base(), 100u);
        EXPECT_EQ(saved.monotonic_ns(), 7u);
        EXPECT_EQ(saved.pid(), 10u);
        EXPECT_EQ(saved.tid(), 20u);
        EXPECT_EQ(saved.hostname(), "host");
        EXPECT_EQ(saved.process(), "app");
        EXPECT_EQ(saved.message(), "message");

        const auto views = [](Record record) {
            return std::array{as_blob(record.hostname()), as_blob(record.process()),
                              as_blob(record.tag()), as_blob(record.message()),
                              as_blob(record.format()), record.blob()};
        };
        const auto fields = views(saved);
        const auto original = views(first->record);

        for (std::size_t index = 0; index < fields.size(); ++index) {
            EXPECT_EQ(fields[index].data(), original[index].data());
            EXPECT_TRUE(overlaps(memory, fields[index]));
        }

        const auto& reversed = *(++reader.rbegin());
        EXPECT_EQ(reversed.message().data(), saved.message().data());
        EXPECT_TRUE(check_integrity(reversed));
        auto newest = reader.crend();
        const auto borrowed = *--newest;
        --newest;
        EXPECT_EQ((*newest).counter(), 2u);
        EXPECT_EQ(borrowed.blob().data(), saved.blob().data());
        EXPECT_EQ(borrowed.tag(), entry.tag);
        EXPECT_EQ(borrowed.format(), entry.format);
        EXPECT_TRUE(check_integrity(borrowed));
    }


    TEST_F(CollectionTest, PayloadDamageIsDetectedByExplicitVerification)
    {
        ASSERT_TRUE(rings.write(4, {.monotonic_ns = 1, .message = "first"}));
        const auto second = rings.write(4, {.monotonic_ns = 7, .tag = "network", .message = "abc"});
        ASSERT_TRUE(second);
        ASSERT_TRUE(rings.write(4, {.monotonic_ns = 2, .message = "last"}));

        const auto reader = *rings.buffer(4);
        auto data = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 4));
        data[second.offset + RecordHeader::serialized_size + 7] ^= std::byte{1};
        const auto damaged = memory;

        EXPECT_EQ(collect(reader.oldest_first()), (Counters{1, 2, 3}));
        EXPECT_EQ(collect(reader.newest_first()), (Counters{3, 2, 1}));
        EXPECT_EQ(collect(reader.after(1)), (Counters{2, 3}));
        EXPECT_EQ(collect(reader.after(1) | std::views::reverse), (Counters{3, 2}));
        const auto found = reader.find_after(1);
        ASSERT_TRUE(found);
        EXPECT_EQ(found->offset, second.offset);
        EXPECT_EQ(found->record.tag(), "network");
        EXPECT_FALSE(check_payload(found->record));
        EXPECT_FALSE(check_integrity(found->record));
        EXPECT_EQ(found->record.monotonic_ns(), 7u);
        const auto by_index = reader.from_end(1);
        ASSERT_TRUE(by_index);
        EXPECT_EQ(by_index->offset, second.offset);
        EXPECT_EQ(reader.validate(), RingError::corrupted_record);
        EXPECT_EQ(rings.validate(), RingError::corrupted_record);
        EXPECT_EQ(memory, damaged);

        ASSERT_TRUE(rings.repair());
        EXPECT_EQ(collect(reader), (Counters{1, 3}));
        EXPECT_EQ(rings.validate(), RingError::none);
    }


    TEST_F(CollectionTest, NavigationDoesNotTrustCrcAsAStructuralCheck)
    {
        for (int i = 0; i < 5; ++i)
            ASSERT_TRUE(rings.write(4, {}));

        const auto reader = *rings.buffer(4);
        auto data = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 4));
        using Layout = RecordHeader::Layout;
        for (auto offset : {Layout::offset<&RecordHeader::crc>(), Layout::offset<&RecordHeader::pid>(),
                            2 * RecordHeader::serialized_size + Layout::offset<&RecordHeader::pid>(),
                            4 * RecordHeader::serialized_size + Layout::offset<&RecordHeader::crc>()}) {
            SCOPED_TRACE(offset);
            data[offset] ^= std::byte{1};
            EXPECT_EQ(collect(reader), (Counters{1, 2, 3, 4, 5}));
            EXPECT_EQ(collect(reader.newest_first()), (Counters{5, 4, 3, 2, 1}));
            EXPECT_EQ(std::ranges::count_if(reader, check_integrity), 4);
            EXPECT_EQ(reader.validate(), RingError::corrupted_record);
            data[offset] ^= std::byte{1};
        }
    }


    TEST_F(CollectionTest, DirectionalRangesOnlyCheckVisitedRecords)
    {
        for (int i = 0; i < 5; ++i)
            ASSERT_TRUE(rings.write(4, {}));

        auto data = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 4));
        const auto signature = RecordHeader::Layout::offset<&RecordHeader::signature>();
        data[signature] ^= std::byte{1};
        const auto reader = *rings.buffer(4);
        EXPECT_EQ(reader.begin().error(), RingError::corrupted_record);
        EXPECT_EQ(reader.rbegin().error(), RingError::none);
        EXPECT_EQ(collect(reader.newest_first() | std::views::take(2)), (Counters{5, 4}));
        EXPECT_EQ(collect(reader.after(4)), Counters{5});
        EXPECT_EQ(collect(reader.after(4) | std::views::reverse), Counters{5});

        data[signature] ^= std::byte{1};
        data[4 * RecordHeader::serialized_size + signature] ^= std::byte{1};
        EXPECT_EQ(reader.rbegin().error(), RingError::corrupted_record);
        EXPECT_EQ(reader.begin().error(), RingError::none);
        EXPECT_EQ(collect(reader.oldest_first() | std::views::take(2)), (Counters{1, 2}));
    }


    TEST_F(CollectionTest, DirectionalTraversalRejectsInconsistentStoredCount)
    {
        for (int i = 0; i < 5; ++i)
            ASSERT_TRUE(rings.write(4, {}));

        auto state = fixture::ring(MutableBlob{memory}, sizes, 4).first(RingState::serialized_size);
        constexpr auto crc = RingState::Layout::offset<&RingState::crc>();
        write_at(state, RingState::Layout::offset<&RingState::count>(), std::uint64_t{3});
        write_at(state, crc, crc32(state.first(crc)));
        const auto reader = *rings.buffer(4);
        auto forward = reader.begin();
        auto reverse = reader.rbegin();
        EXPECT_EQ((*forward++).counter(), 1u);
        EXPECT_EQ((*forward++).counter(), 2u);
        EXPECT_EQ(forward, reader.end());
        EXPECT_EQ(forward.error(), RingError::corrupted_link);
        EXPECT_EQ((*reverse++).counter(), 5u);
        EXPECT_EQ((*reverse++).counter(), 4u);
        EXPECT_EQ(reverse, reader.rend());
        EXPECT_EQ(reverse.error(), RingError::corrupted_link);
    }


    TEST_F(CollectionTest, DirectionalTraversalRejectsBadLengthAndCounter)
    {
        for (int i = 0; i < 5; ++i)
            ASSERT_TRUE(rings.write(4, {}));

        const auto reader = *rings.buffer(4);
        constexpr auto length = RecordHeader::serialized_size;
        auto middle = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 4)).subspan(2 * length);
        constexpr auto field = RecordHeader::Layout::offset<&RecordHeader::message_size>();

        // One extra byte fits the supplied span but overlaps the next record.
        write_at(middle, field, message_size_t{1});
        EXPECT_EQ(collect(reader.oldest_first()), (Counters{1, 2}));
        EXPECT_EQ(collect(reader.newest_first()), (Counters{5, 4}));
        EXPECT_FALSE(reader.find_after(2));
        EXPECT_FALSE(reader.from_end(2));

        write_at(middle, field, std::numeric_limits<message_size_t>::max());
        EXPECT_EQ(collect(reader.oldest_first()), (Counters{1, 2}));
        EXPECT_EQ(collect(reader.newest_first()), (Counters{5, 4}));

        // Encode a good CRC and valid links, but exceed the state's watermark.
        ASSERT_TRUE(write_record(middle, maximum, length, length, {}));
        EXPECT_EQ(collect(reader.oldest_first()), (Counters{1, 2}));
        EXPECT_EQ(collect(reader.newest_first()), (Counters{5, 4}));
        EXPECT_NE(reader.after(2).begin().error(), RingError::none);
    }


    TEST_F(CollectionTest, BoundedCorruption)
    {
        for (int number = 0; number < 5; ++number)
            ASSERT_TRUE(rings.write(4, {}));

        const auto healthy = memory;
        const auto base = fixture::start(sizes, 4) + RingState::serialized_size;

        for (auto offset : std::array<std::size_t, 8>{
                 8, 24, stride + 8, stride + 24, 2 * stride + 8, 2 * stride + 24,
                 4 * stride + 8, 4 * stride + 24}) {
            SCOPED_TRACE(offset);
            memory[base + offset] ^= std::byte{1};
            const auto reader = *rings.buffer(4);
            auto current = reader.begin();
            const auto finish = reader.end();
            std::size_t steps{};

            for (; current != finish; ++current) {
                ASSERT_LT(steps++, 5u);
                EXPECT_TRUE(check_integrity(*current));
            }

            EXPECT_NE(current.error(), RingError::none);
            auto reverse = reader.rbegin();
            const auto stop = reader.rend();
            steps = 0;

            for (; reverse != stop; ++reverse) {
                ASSERT_LT(steps++, 5u);
                EXPECT_TRUE(check_integrity(*reverse));
            }

            EXPECT_NE(reverse.error(), RingError::none);
            memory[base + offset] ^= std::byte{1};
            EXPECT_EQ(memory, healthy);
        }

        auto middle = MutableBlob{memory}.subspan(base + 2 * stride);
        ASSERT_TRUE(update_next(middle, maximum));
        EXPECT_NE(rings.validate(), RingError::none);
        EXPECT_EQ(collect(*rings.buffer(4)), (Counters{1, 2}));

        ASSERT_TRUE(update_next(middle, 2 * stride));
        auto current = rings.buffer(4)->begin();
        const auto end = rings.buffer(4)->end();
        std::size_t steps{};

        for (; current != end; ++current)
            ASSERT_LT(steps++, 5u);

        EXPECT_EQ(current.error(), RingError::corrupted_link);
        ASSERT_TRUE(update_prev(middle, maximum));
        const auto reader = *rings.buffer(4);
        EXPECT_EQ(collect(reader.newest_first()), (Counters{5, 4}));
        expect_interrupted(reader | std::views::reverse, {5, 4});
        EXPECT_EQ(collect(reader.after(0)), (Counters{1, 2}));
        expect_interrupted(reader.after(0) | std::views::reverse, {5, 4});
        EXPECT_TRUE(reader.after(1).empty());
        EXPECT_NE(reader.after(1).begin().error(), RingError::none);
        EXPECT_TRUE(collect(reader.after(1) | std::views::reverse).empty());
        EXPECT_EQ(collect(reader.after(4) | std::views::reverse), Counters{5});
    }


    TEST_F(CollectionTest, RejectMalformedDistancesEvenWithMatchingInverse)
    {
        for (int i = 0; i < 5; ++i)
            ASSERT_TRUE(rings.write(4, {}));

        const auto reader = *rings.buffer(4);
        const auto cap = reader.capacity();
        auto data = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 4));
        auto middle = data.subspan(2 * stride);
        for (auto change : {update_next, update_prev}) {
            // Include a target at the very end with no room for a header,
            // and a full extra turn that would alias the correct neighbor.
            for (auto step : Counters{0, 1, stride - 1, 3 * stride - 1, cap, cap + stride, maximum}) {
                SCOPED_TRACE(step);
                ASSERT_TRUE(change(middle, step));
                const auto damaged = read_record(middle);
                ASSERT_TRUE(damaged);
                EXPECT_TRUE(check_integrity(*damaged));
                const auto before = memory;
                EXPECT_EQ(rings.validate(), RingError::corrupted_link);
                EXPECT_EQ(collect(reader), (Counters{1, 2}));
                EXPECT_EQ(collect(reader.newest_first()), (Counters{5, 4}));
                EXPECT_FALSE(reader.from_end(2));
                EXPECT_FALSE(reader.find_after(2));
                Memory output(cap);
                const auto prefix = reader.copy_after(0, output);
                EXPECT_EQ(prefix.error, RingError::corrupted_link);
                EXPECT_EQ(prefix.records, 2u);
                EXPECT_EQ(prefix.cursor, (ReadCursor{2, stride}));
                EXPECT_EQ(memory, before);
                ASSERT_TRUE(rings.repair());
                EXPECT_EQ(rings.validate(), RingError::none);
                EXPECT_EQ(collect(reader), (Counters{1, 2, 3, 4, 5}));
            }
        }
    }


    TEST_F(CollectionTest, InvalidClosingDistanceBlocksEvictionBeforeReservation)
    {
        for (int i = 0; i < 7; ++i)
            ASSERT_TRUE(rings.write(4, {}));

        auto data = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 4));
        const auto reader = *rings.buffer(4);
        ASSERT_TRUE(update_prev(data.subspan(2 * stride), stride + data.size()));
        ASSERT_TRUE(update_next(data.subspan(stride), stride + data.size()));
        const auto before = memory;
        EXPECT_EQ(reader.begin().error(), RingError::corrupted_link);
        EXPECT_EQ(reader.rbegin().error(), RingError::corrupted_link);
        EXPECT_FALSE(reader.first());
        EXPECT_FALSE(reader.last());
        EXPECT_EQ(rings.validate(), RingError::corrupted_link);
        EXPECT_EQ(rings.write(4, {}).error, RingError::corrupted_link);
        EXPECT_EQ(memory, before);
        ASSERT_TRUE(rings.repair());
        ASSERT_EQ(rings.validate(), RingError::none);
        EXPECT_EQ(collect(reader), (Counters{3, 4, 5, 6, 7}));
        EXPECT_EQ(rings.write(4, {}).counter, 8u);
    }


    TEST_F(CollectionTest, ReciprocalCycleShorterThanStoredCount)
    {
        for (int number = 0; number < 5; ++number)
            ASSERT_TRUE(rings.write(4, {}));

        const auto reader = *rings.buffer(4);
        const auto oldest = reader.first();
        const auto newest = reader.last();
        ASSERT_TRUE(oldest);
        ASSERT_TRUE(newest);
        auto data = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 4));
        const auto skip = newest->offset - oldest->offset;
        ASSERT_TRUE(update_next(data.subspan(oldest->offset), skip));
        ASSERT_TRUE(update_prev(data.subspan(newest->offset), skip));

        EXPECT_EQ(reader.validate(), RingError::corrupted_link);
        EXPECT_FALSE(reader.from_end(1));
        EXPECT_FALSE(reader.find_after(1));
        auto forward = reader.begin();
        EXPECT_EQ((*forward).counter(), 1u);
        EXPECT_EQ(++forward, reader.end());
        EXPECT_EQ(forward.error(), RingError::corrupted_link);

        auto backward = reader.rbegin();
        EXPECT_EQ((*backward).counter(), 5u);
        EXPECT_EQ(++backward, reader.rend());
        EXPECT_EQ(backward.error(), RingError::corrupted_link);
        EXPECT_NE(backward, reader.rbegin());
        EXPECT_NE(forward, reader.begin());
        EXPECT_NE(backward, rings.buffer(0)->rend());
    }


    TEST_F(CollectionTest, CorruptionStopsAtInteriorSubrangeBounds)
    {
        for (int i = 0; i < 5; ++i)
            ASSERT_TRUE(rings.write(4, {}));

        const auto reader = *rings.buffer(4);
        auto data = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 4));
        ASSERT_TRUE(update_prev(data.subspan(2 * RecordHeader::serialized_size), invalid_offset));

        auto first = reader.begin();
        ++first;
        auto last = reader.end();
        --last;
        const auto interior = std::ranges::subrange(first, last);

        auto forward = interior.begin();
        EXPECT_EQ((*forward).counter(), 2u);
        EXPECT_EQ(++forward, reader.end());
        EXPECT_NE(forward, interior.end());
        EXPECT_NE(reader.end(), interior.end());
        const auto another_end = rings.buffer(4)->end();
        EXPECT_EQ(reader.end(), another_end);
        EXPECT_EQ(forward, another_end);
        EXPECT_NE(forward.error(), RingError::none);
        EXPECT_NE(forward, rings.buffer(0)->end());

        expect_interrupted(interior, {2});
        expect_interrupted(interior | std::views::reverse, {4});
        EXPECT_THROW(static_cast<void>(std::ranges::distance(interior)), RingError);
        EXPECT_THROW(static_cast<void>(std::ranges::distance(interior | std::views::reverse)), RingError);

        // A backwards filter seeks a match internally without checking end().
        const auto early = [](const Record& record) { return record.counter() == 1; };
        expect_interrupted(reader | std::views::filter(early) | std::views::reverse, {});
    }


    TEST_F(CollectionTest, IndependentRepairPreservesOtherIterators)
    {
        ASSERT_TRUE(rings.write(1, {}));
        ASSERT_TRUE(rings.write(4, {.message = "discard"}));
        ASSERT_TRUE(rings.write(1, {}));
        const auto reader = *rings.buffer(1);
        auto current = reader.begin();
        const auto before = memory;
        const auto damaged = fixture::start(sizes, 4);
        memory[damaged + RingState::serialized_size + RecordHeader::serialized_size] ^= std::byte{1};

        ASSERT_TRUE(rings.repair());
        EXPECT_TRUE(std::equal(before.begin(), before.begin() + damaged, memory.begin()));
        EXPECT_EQ((*(current++)).counter(), 1u);
        EXPECT_EQ((*current).counter(), 3u);
        EXPECT_EQ(++current, reader.end());
        EXPECT_EQ(current.error(), RingError::none);
        EXPECT_EQ(rings.buffer(4)->count(), 0u);
    }


    TEST_F(CollectionTest, IndependentEviction)
    {
        ASSERT_TRUE(rings.write(1, {}));
        ASSERT_TRUE(rings.write(4, {}));
        const auto before = memory;

        for (counter_t number = 3; number <= 1002; ++number) {
            const auto result = rings.write(0, {});
            ASSERT_TRUE(result);
            EXPECT_EQ(result.counter, number);
            EXPECT_EQ(result.evicted, number > 3 ? 1u : 0u);
        }

        for (std::size_t i = 1; i < sizes.size(); ++i)
            EXPECT_TRUE(std::ranges::equal(fixture::ring(Blob{memory}, sizes, i),
                                           fixture::ring(Blob{before}, sizes, i)));
        EXPECT_EQ(collect(*rings.buffer(0)), Counters{1002});
        EXPECT_EQ(collect(*rings.buffer(1)), Counters{1});
        EXPECT_EQ(collect(*rings.buffer(4)), Counters{2});
        EXPECT_EQ(rings.validate(), RingError::none);
    }


    TEST_F(CollectionTest, GlobalCopiesAndOverflow)
    {
        ASSERT_TRUE(rings.write(0, {}));

        for (auto side : {0, 1}) {
            storage::state_bytes(MutableBlob{memory}, side).front() ^= std::byte{1};
            EXPECT_FALSE(rings.counter());
            ASSERT_TRUE(rings.repair().state_reconstructed);
            EXPECT_EQ(rings.counter(), 1u);
        }

        fixture::counter(memory, maximum);

        const auto before = memory;
        EXPECT_EQ(rings.write(1, {}).error, RingError::counter_overflow);
        EXPECT_EQ(memory, before);
    }

    TEST_F(CollectionTest, ClockGenerationsPreserveIdentityAndRecordBytes)
    {
        const auto original = memory;
        auto invalid = fixture::metadata;
        invalid.storage_uuid = {};
        EXPECT_EQ(rings.initialize(sizes, invalid), RingError::invalid_configuration);
        EXPECT_EQ(rings.update_clock({}), RingError::invalid_configuration);
        EXPECT_EQ(memory, original);
        ASSERT_EQ(rings.metadata(), fixture::metadata);

        ASSERT_TRUE(rings.write(4, {.time_base = maximum, .monotonic_ns = 23}));
        const auto before = memory;
        auto changed = fixture::metadata;
        changed.clock = {{55, 66}, 8, 1000000000, std::numeric_limits<std::int64_t>::min(), 17};
        ASSERT_EQ(rings.update_clock(changed.clock), RingError::none);
        EXPECT_EQ(rings.metadata(), changed);
        EXPECT_EQ(rings.counter(), 1u);
        for (auto side : {0, 1}) {
            const auto info = storage::metadata_bytes(Blob{memory}, side);
            EXPECT_EQ(read_at<std::uint64_t>(info, 8), 2u);
            EXPECT_TRUE(std::ranges::equal(storage::state_bytes(Blob{memory}, side),
                                           storage::state_bytes(Blob{before}, side)));
        }
        EXPECT_TRUE(std::ranges::equal(fixture::ring(Blob{memory}, sizes, 4),
                                       fixture::ring(Blob{before}, sizes, 4)));

        ASSERT_EQ(rings.write(4, {.time_base = 8, .monotonic_ns = 0}).counter, 2u);
        auto relocated = memory;
        RingBuffers reopened{relocated};
        EXPECT_EQ(reopened.metadata(), changed);
        EXPECT_EQ(reopened.validate(), RingError::none);
        const auto reader = *reopened.buffer(4);
        EXPECT_EQ(collect(reader), (Counters{1, 2}));
        EXPECT_EQ(reader.first()->record.time_base(), maximum);
        EXPECT_EQ(reader.last()->record.monotonic_ns(), 0u);
    }


    TEST_F(CollectionTest, MissingOrConflictingIdentityIsNeverReplaced)
    {
        ASSERT_TRUE(rings.write(2, {.message = "survivor"}));
        const auto healthy = memory;
        auto other = storage::metadata_bytes(MutableBlob{memory}, 1);
        other[storage::Metadata::Layout::offset<&storage::Metadata::uuid_low>()] ^= std::byte{1};
        fixture::checksum<storage::Metadata>(other);
        const auto conflicting = memory;
        EXPECT_EQ(rings.repair(sizes).error, RingError::metadata_lost);
        EXPECT_EQ(memory, conflicting);

        for (auto side : {0, 1})
            std::ranges::fill(storage::metadata_bytes(MutableBlob{memory}, side), std::byte{});
        const auto lost = memory;
        EXPECT_FALSE(rings.metadata());
        EXPECT_EQ(rings.validate(), RingError::metadata_lost);
        EXPECT_EQ(rings.repair().error, RingError::metadata_lost);
        EXPECT_EQ(rings.repair(sizes).error, RingError::metadata_lost);
        EXPECT_FALSE(rings.write(0, {}));
        EXPECT_EQ(memory, lost);

        std::ranges::copy(storage::metadata_bytes(Blob{healthy}, 1), other.begin());
        ASSERT_TRUE(rings.repair().metadata_restored);
        EXPECT_EQ(memory, healthy);
    }


    TEST(CollectionRecoveryTest, ContiguousDamageAtEitherEdgeOrAcrossRingBoundary)
    {
        constexpr auto length = RecordHeader::serialized_size;
        constexpr std::size_t count = 128;
        constexpr std::array<std::uint64_t, 2> sizes{
            header + count * length, header + count * length
        };
        constexpr auto side = storage::data_offset(sizes.size());
        constexpr auto state = RingState::serialized_size;
        constexpr std::size_t slack = 67;
        Memory original(*RingBuffers::required_size(sizes) + slack);
        RingBuffers rings{original};
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
        for (std::size_t i = 0; i < 2 * count; ++i)
            ASSERT_TRUE(rings.write(i % 2, {.time_base = 2 * count - i, .monotonic_ns = i % 7}));

        // The suffix must be anchored to the supplied span, beyond the slack.
        EXPECT_EQ(read_at<std::uint64_t>(Blob{original}.last(storage::config_size), 0),
                  storage::Config::magic);
        constexpr std::size_t boundary = side + sizes[0];
        const auto extent = state + 40 * length;
        for (const auto [begin, end] : {
                 std::pair<std::size_t, std::size_t>{0, side + extent},
                 std::pair{boundary - extent, boundary + extent},
                 std::pair{original.size() - slack - storage::trailer_size(sizes.size()) - extent, original.size()}}) {
            SCOPED_TRACE(begin);
            auto copy = original;
            std::fill(copy.begin() + begin, copy.begin() + end, std::byte{0xA5});
            RingBuffers damaged{copy};
            ASSERT_NE(damaged.validate(), RingError::none);
            const auto repair = damaged.repair();
            ASSERT_TRUE(repair);
            EXPECT_EQ(damaged.metadata(), fixture::metadata);
            EXPECT_EQ(damaged.counter(), 2 * count);
            ASSERT_EQ(damaged.validate(), RingError::none);
            for (std::size_t i = 0; i < sizes.size(); ++i) {
                Counters expected;
                for (std::size_t j = 0; j < count; ++j) {
                    const auto start = side + i * sizes[0] + state + j * length;
                    if (start >= end || start + length <= begin)
                        expected.push_back(2 * j + i + 1);
                }
                ASSERT_TRUE(damaged.buffer(i));
                EXPECT_EQ(collect(*damaged.buffer(i)), expected);
                std::ranges::reverse(expected);
                EXPECT_EQ(collect(damaged.buffer(i)->newest_first()), expected);
            }
            EXPECT_EQ(damaged.write(1, {}).counter, 2 * count + 1);
        }
    }


    TEST_F(CollectionTest, AfterNearCounterLimit)
    {
        fixture::counter(memory, maximum - 3);

        ASSERT_EQ(rings.write(3, {}).counter, maximum - 2);
        ASSERT_EQ(rings.write(0, {}).counter, maximum - 1);
        ASSERT_EQ(rings.write(3, {}).counter, maximum);

        const auto reader = *rings.buffer(3);
        EXPECT_EQ(collect(reader.after(maximum - 3)), (Counters{maximum - 2, maximum}));
        EXPECT_EQ(collect(reader.after(maximum - 1)), Counters{maximum});
        EXPECT_TRUE(reader.after(maximum).empty());
        EXPECT_EQ(reader.validate(), RingError::none);
        EXPECT_EQ(rings.validate(), RingError::none);
    }


    TEST_F(CollectionTest, ValidateAllMappingIndicesBeforeMutation)
    {
        EXPECT_EQ(rings.severity_mapping(), SeverityMapping{});
        const auto healthy = memory;
        for (std::size_t i = 0; i < mapping.size(); ++i) {
            for (auto invalid : {std::uint64_t{sizes.size()}, maximum}) {
                auto bad = mapping;
                bad[i] = invalid;
                EXPECT_EQ(rings.initialize(sizes, fixture::metadata, bad), RingError::invalid_configuration);
                EXPECT_EQ(memory, healthy);
            }
        }
    }


    TEST_F(CollectionTest, SharedRingsPreserveSeverityAndGlobalOrder)
    {
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata, mapping), RingError::none);
        EXPECT_EQ(rings.severity_mapping(), mapping);
        const auto empty = memory;
        EXPECT_EQ(rings.write({.severity = Severity::system}).error, RingError::invalid_entry);
        EXPECT_EQ(rings.write({.severity = static_cast<Severity>(8)}).error, RingError::invalid_entry);
        EXPECT_EQ(rings.write(1, {.severity = static_cast<Severity>(255)}).error, RingError::invalid_entry);
        EXPECT_EQ(memory, empty);

        EXPECT_EQ(rings.write_system({}).counter, 1u);
        EXPECT_EQ(rings.write({.severity = Severity::fatal}).counter, 2u);
        EXPECT_EQ(rings.write({.severity = Severity::debug}).counter, 3u);
        EXPECT_EQ(rings.write({.severity = Severity::warning}).counter, 4u);
        EXPECT_EQ(rings.write({.severity = Severity::critical}).counter, 5u);
        EXPECT_EQ(rings.write({.severity = Severity::error}).counter, 6u);
        EXPECT_EQ(rings.write({}).counter, 7u);
        EXPECT_EQ(rings.write({.severity = Severity::trace}).counter, 8u);

        EXPECT_EQ(collect(*rings.buffer(4)), (Counters{1, 2, 5}));
        EXPECT_EQ(collect(*rings.buffer(3)), (Counters{4, 7}));
        EXPECT_EQ(collect(*rings.buffer(2)), (Counters{3, 8}));
        EXPECT_EQ(collect(*rings.buffer(1)), Counters{6});
        EXPECT_EQ(rings.buffer(0)->count(), 0u);
        EXPECT_TRUE(std::ranges::equal(*rings.buffer(3), std::array{Severity::warning, Severity::info},
                                       {}, &Record::severity));
        EXPECT_TRUE(std::ranges::equal(rings.buffer(2)->newest_first(), std::array{Severity::trace, Severity::debug},
                                       {}, &Record::severity));

        std::array<std::byte, 3 * stride> bytes{};
        const auto copy = rings.buffer(4)->copy_after(0, bytes);
        ASSERT_EQ(copy.error, RingError::none);
        ASSERT_EQ(copy.bytes, bytes.size());
        const RecordBatch batch{bytes};
        ASSERT_EQ(batch.validate(), RingError::none);
        EXPECT_TRUE(std::ranges::equal(batch, std::array{Severity::system, Severity::fatal, Severity::critical},
                                       {}, &Record::severity));

        // An explicit ring selection never rewrites the level, even during physical repair.
        ASSERT_EQ(rings.write(0, {.severity = Severity::trace}).counter, 9u);
        fixture::erase_states(fixture::ring(MutableBlob{memory}, sizes, 0));
        ASSERT_TRUE(rings.repair());
        EXPECT_EQ(rings.buffer(0)->first()->record.severity(), Severity::trace);
        EXPECT_EQ(rings.counter(), 9u);
        EXPECT_EQ(rings.validate(), RingError::none);
    }


    TEST_F(CollectionTest, DamagedSeverityDoesNotChangeRoutingOrOtherRecords)
    {
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata, mapping), RingError::none);
        ASSERT_TRUE(rings.write_system({}));
        ASSERT_TRUE(rings.write({.severity = Severity::fatal}));
        ASSERT_TRUE(rings.write({.severity = Severity::debug}));
        ASSERT_TRUE(rings.write({.severity = Severity::critical}));
        const auto original = memory;
        for (auto replacement : {std::byte{5}, std::byte{255}}) {
            std::ranges::copy(original, memory.begin());
            auto data = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 4));
            data[stride + RecordHeader::Layout::offset<&RecordHeader::severity>()] = replacement;
            EXPECT_EQ(rings.validate(), RingError::corrupted_record);
            ASSERT_TRUE(rings.repair());
            EXPECT_EQ(rings.severity_mapping(), mapping);
            EXPECT_EQ(collect(*rings.buffer(4)), (Counters{1, 4}));
            EXPECT_EQ(collect(*rings.buffer(2)), Counters{3});
            EXPECT_TRUE(std::ranges::equal(*rings.buffer(4), std::array{Severity::system, Severity::critical},
                                           {}, &Record::severity));
            ASSERT_EQ(rings.write({.severity = Severity::fatal}).counter, 5u);
            EXPECT_EQ(rings.buffer(4)->last()->record.severity(), Severity::fatal);
            EXPECT_EQ(rings.validate(), RingError::none);
        }
    }


    TEST_F(CollectionTest, RecoverMappingFromEitherReplica)
    {
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata, mapping), RingError::none);
        ASSERT_TRUE(rings.write({.severity = Severity::critical}));
        const auto healthy = memory;
        for (auto side : {0, 1}) {
            auto config = storage::config_bytes(MutableBlob{memory}, side);
            for (auto replacement : {std::uint64_t{0}, maximum}) {
                write_at(config, mapping_offset, replacement);
                EXPECT_EQ(rings.validate(), RingError::configuration_lost);
                EXPECT_FALSE(rings.severity_mapping());
                EXPECT_FALSE(rings.write_system({}));
                ASSERT_TRUE(rings.repair().configuration_restored);
                EXPECT_EQ(memory, healthy);

                // Even a checksummed replacement must match the identity block.
                write_at(config, mapping_offset, replacement);
                fixture::checksum<storage::Config>(config);
                EXPECT_EQ(rings.validate(), RingError::configuration_lost);
                ASSERT_TRUE(rings.repair().configuration_restored);
                EXPECT_EQ(memory, healthy);
            }
        }
    }


    TEST_F(CollectionTest, LostMappingRequiresOriginalFallback)
    {
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata, mapping), RingError::none);
        ASSERT_TRUE(rings.write({.severity = Severity::error}));
        const auto healthy = memory;
        for (auto side : {0, 1})
            storage::table(MutableBlob{memory}, sizes.size(), side).front() ^= std::byte{1};
        ASSERT_TRUE(rings.repair(sizes).configuration_restored);
        EXPECT_EQ(memory, healthy);

        for (auto side : {0, 1}) {
            auto config = storage::config_bytes(MutableBlob{memory}, side);
            write_at(config, mapping_offset, std::uint64_t{sizes.size()});
            fixture::checksum<storage::Config>(config);
        }
        const auto damaged = memory;
        EXPECT_EQ(rings.validate(), RingError::configuration_lost);
        EXPECT_FALSE(rings.size());
        EXPECT_EQ(rings.repair().error, RingError::configuration_lost);
        EXPECT_EQ(rings.repair(sizes).error, RingError::invalid_configuration);
        auto wrong = mapping;
        wrong.back() = 0;
        EXPECT_EQ(rings.repair(sizes, wrong).error, RingError::invalid_configuration);
        EXPECT_EQ(memory, damaged);
        ASSERT_TRUE(rings.repair(sizes, mapping).configuration_restored);
        EXPECT_EQ(memory, healthy);
    }


    TEST_F(CollectionTest, ConfigurationLossAndVersion)
    {
        ASSERT_TRUE(rings.write(2, {}));
        const auto healthy = memory;

        storage::table(MutableBlob{memory}, sizes.size(), 0).front() ^= std::byte{1};
        ASSERT_TRUE(rings.repair().configuration_restored);
        EXPECT_EQ(memory, healthy);

        for (auto side : {0, 1})
            std::ranges::fill(storage::config_bytes(MutableBlob{memory}, side), std::byte{});
        const auto damaged = memory;
        EXPECT_EQ(rings.repair().error, RingError::configuration_lost);
        EXPECT_EQ(memory, damaged);
        ASSERT_TRUE(rings.repair(sizes));
        EXPECT_EQ(memory, healthy);

        memory[7] = std::byte{2};
        fixture::checksum<storage::Config>(memory);
        EXPECT_EQ(rings.validate(), RingError::unsupported_version);
        EXPECT_EQ(rings.repair(sizes).error, RingError::unsupported_version);
    }


    TEST_F(CollectionTest, RejectWrongFallbackAndOverlap)
    {
        storage::table(MutableBlob{memory}, sizes.size(), 0).front() ^= std::byte{1};
        storage::table(MutableBlob{memory}, sizes.size(), 1).front() ^= std::byte{1};
        auto wrong = sizes;
        std::swap(wrong[0], wrong[1]);
        const auto damaged = memory;
        EXPECT_EQ(rings.repair(wrong).error, RingError::invalid_configuration);
        EXPECT_EQ(memory, damaged);
        ASSERT_TRUE(rings.repair(sizes));

        // Make both CRC-valid descriptors point at the first ring.
        for (std::size_t copy = 0; copy < 2; ++copy) {
            auto config = storage::config_bytes(MutableBlob{memory}, copy);
            auto table = storage::table(MutableBlob{memory}, sizes.size(), copy);

            std::copy_n(table.begin(), 20, table.begin() + 20);
            Crc32 checksum;

            for (std::size_t offset = 0; offset < 100; offset += 20)
                checksum.append(table.subspan(offset, 16));

            write_at(config, storage::Config::Layout::offset<&storage::Config::table_crc>(), checksum.value());
            fixture::checksum<storage::Config>(config);
        }

        const auto overlapping = memory;
        EXPECT_EQ(rings.validate(), RingError::configuration_lost);
        EXPECT_FALSE(rings.write(1, {}));
        EXPECT_EQ(memory, overlapping);
    }


    TEST_F(CollectionTest, RecoverFromRecordsOrWatermarkAlone)
    {
        ASSERT_TRUE(rings.write(0, {}));
        ASSERT_TRUE(rings.write(1, {}));
        ASSERT_TRUE(rings.write(0, {}));

        fixture::erase_counters(memory);
        fixture::erase_states(fixture::ring(MutableBlob{memory}, sizes, 0));
        const auto recovered = rings.repair();
        ASSERT_TRUE(recovered);
        EXPECT_EQ(recovered.counter, 3u);
        EXPECT_EQ(collect(*rings.buffer(0)), Counters{3});
        EXPECT_EQ(collect(*rings.buffer(1)), Counters{2});

        fixture::erase_counters(memory);
        fixture::records(fixture::ring(MutableBlob{memory}, sizes, 0)).front() ^= std::byte{1};
        ASSERT_TRUE(rings.repair());
        EXPECT_TRUE(collect(*rings.buffer(0)).empty());
        EXPECT_EQ(collect(*rings.buffer(1)), Counters{2});
        EXPECT_EQ(rings.write(1, {}).counter, 4u);
    }


    TEST(CollectionRecoveryTest, PartialBinaryFieldLeavesHoleBetweenSurvivors)
    {
        constexpr auto unit = stride + 1 + 4;
        const Counters sizes{header + 3 * unit};
        Memory memory(*RingBuffers::required_size(sizes));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
        ASSERT_TRUE(rings.write(0, {.message = "A", .blob = as_blob("aaaa")}));
        ASSERT_TRUE(rings.write(0, {.message = "B", .blob = as_blob("bbbb")}));
        ASSERT_TRUE(rings.write(0, {.message = "C", .blob = as_blob("cccc")}));
        ASSERT_EQ(rings.validate(), RingError::none);

        auto data = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 0));
        auto middle = data.subspan(unit, unit);
        // The last two bytes still hold the previous value. Keep the intended CRC.
        std::ranges::copy(as_blob("xy"), middle.last(2).begin());
        const auto partial = read_record(middle);
        ASSERT_TRUE(partial);
        EXPECT_EQ(partial->size(), unit);
        EXPECT_EQ(partial->counter(), 2u);
        EXPECT_EQ(partial->message(), "B");
        EXPECT_TRUE(std::ranges::equal(partial->blob(), as_blob("bbxy")));
        EXPECT_TRUE(partial->valid_links());
        EXPECT_FALSE(check_payload(*partial));
        EXPECT_EQ(rings.validate(), RingError::corrupted_record);

        const auto result = rings.repair();
        ASSERT_EQ(result.error, RingError::none);
        EXPECT_EQ(result.recovered, 2u);
        EXPECT_EQ(result.discarded, 1u);
        ASSERT_EQ(rings.validate(), RingError::none);
        const auto reader = rings.buffer(0);
        ASSERT_TRUE(reader);
        EXPECT_EQ(collect(*reader), (Counters{1, 3}));
        EXPECT_EQ(collect(reader->newest_first()), (Counters{3, 1}));
        const auto a = reader->first();
        const auto c = reader->last();
        ASSERT_TRUE(a);
        ASSERT_TRUE(c);
        EXPECT_EQ(a->offset, 0u);
        EXPECT_EQ(c->offset, 2 * unit);
        EXPECT_EQ(a->record.message(), "A");
        EXPECT_EQ(c->record.message(), "C");
        EXPECT_TRUE(std::ranges::equal(a->record.blob(), as_blob("aaaa")));
        EXPECT_TRUE(std::ranges::equal(c->record.blob(), as_blob("cccc")));
        EXPECT_EQ(a->record.next(), 2 * unit);
        EXPECT_EQ(c->record.prev(), 2 * unit);
        EXPECT_FALSE(read_record(middle));
    }


    TEST(CollectionRecoveryTest, InterruptedWrapAfterEvictionKeepsReservation)
    {
        constexpr auto unit = stride + 1;
        const Counters sizes{header + 3 * unit};
        Memory memory(*RingBuffers::required_size(sizes));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
        for (const auto message : {"A", "B", "C"})
            ASSERT_TRUE(rings.write(0, {.message = message}));
        ASSERT_EQ(rings.validate(), RingError::none);
        const auto original = memory;

        // Take both global reservations and the pending ring state from a real
        // wrapped append. Restore everything after the interrupted header prefix.
        const auto fourth = rings.write(0, {.message = "D"});
        ASSERT_TRUE(fourth);
        ASSERT_EQ(fourth.counter, 4u);
        ASSERT_EQ(fourth.offset, 0u);
        ASSERT_EQ(fourth.evicted, 1u);
        auto region = fixture::ring(MutableBlob{memory}, sizes, 0);
        const auto previous = fixture::ring(Blob{original}, sizes, 0);
        std::ranges::copy(previous.first(RingState::serialized_size), region.begin());
        auto data = fixture::records(region);
        constexpr auto prefix = RecordHeader::Layout::offset<&RecordHeader::time_base>();
        std::ranges::copy(previous.subspan(RingState::serialized_size + prefix, data.size() - prefix),
                          data.subspan(prefix).begin());
        // Signature and CRC are published only after the complete payload.
        ASSERT_TRUE(invalidate_record(data));
        write_at(data, RecordHeader::Layout::offset<&RecordHeader::crc>(), std::uint32_t{});
        const auto pending = RingBuffer{region}.state();
        ASSERT_TRUE(pending);
        ASSERT_TRUE(pending->pending());
        ASSERT_EQ(pending->counter, 4u);
        ASSERT_FALSE(read_record(data));

        const auto before = memory;
        EXPECT_EQ(rings.write(0, {.message = "E"}).error, RingError::recovery_required);
        EXPECT_EQ(memory, before);
        const auto result = rings.repair();
        ASSERT_EQ(result.error, RingError::none);
        EXPECT_EQ(result.recovered, 2u);
        EXPECT_EQ(result.counter, 4u);
        ASSERT_EQ(rings.validate(), RingError::none);
        const auto reader = rings.buffer(0);
        ASSERT_TRUE(reader);
        const auto check_survivors = [&] {
            auto it = reader->begin();
            ASSERT_NE(it, reader->end());
            EXPECT_EQ(it.cursor(), (ReadCursor{2, unit}));
            EXPECT_EQ((*it).message(), "B");
            ++it;
            ASSERT_NE(it, reader->end());
            EXPECT_EQ(it.cursor(), (ReadCursor{3, 2 * unit}));
            EXPECT_EQ((*it).message(), "C");
        };
        check_survivors();
        EXPECT_EQ(collect(*reader), (Counters{2, 3}));
        EXPECT_EQ(collect(reader->newest_first()), (Counters{3, 2}));

        const auto next = rings.write(0, {.message = "E"});
        ASSERT_EQ(next.error, RingError::none);
        EXPECT_EQ(next.counter, 5u);
        EXPECT_EQ(next.offset, 0u);
        EXPECT_EQ(next.evicted, 0u);
        ASSERT_EQ(rings.validate(), RingError::none);
        check_survivors();
        EXPECT_EQ(collect(*reader), (Counters{2, 3, 5}));
        EXPECT_EQ(collect(reader->newest_first()), (Counters{5, 3, 2}));
        const auto last = reader->last();
        ASSERT_TRUE(last);
        EXPECT_EQ(last->record.message(), "E");
    }


    TEST(CollectionRecoveryTest, RepairDetailsLimitedToSuppliedSpan)
    {
        const Counters sizes{minimum + 1, minimum + 1};
        Memory memory(*RingBuffers::required_size(sizes));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
        ASSERT_TRUE(rings.write(0, {.message = "A"}));
        ASSERT_TRUE(rings.write(1, {.message = "B"}));
        ASSERT_EQ(rings.validate(), RingError::none);
        const auto original = memory;
        auto data = fixture::records(fixture::ring(MutableBlob{memory}, sizes, 1));
        // Only one half of the next-distance pair was updated.
        write_at(data, RecordHeader::Layout::offset<&RecordHeader::next>(), offset_t{1});
        ASSERT_EQ(rings.validate(), RingError::corrupted_link);

        const RepairResult marker{RingError::invalid_state, 17, 23, true, true};
        std::array<RepairResult, 3> details{marker, marker, marker};
        const auto result = rings.repair({}, std::nullopt, std::span{details}.subspan(1, 1));
        ASSERT_EQ(result.error, RingError::none);
        EXPECT_EQ(result.buffers, 2u);
        EXPECT_EQ(result.affected, 1u);
        EXPECT_EQ(result.recovered, 2u);
        EXPECT_EQ(result.discarded, 0u);
        EXPECT_EQ(result.counter, 2u);
        const auto check_detail = [](const RepairResult& actual, const RepairResult& expected) {
            EXPECT_EQ(actual.error, expected.error);
            EXPECT_EQ(actual.recovered, expected.recovered);
            EXPECT_EQ(actual.discarded, expected.discarded);
            EXPECT_EQ(actual.state_lost, expected.state_lost);
            EXPECT_EQ(actual.repaired, expected.repaired);
        };
        check_detail(details[0], marker);
        check_detail(details[1], RepairResult{.recovered = 1});
        check_detail(details[2], marker);
        ASSERT_EQ(rings.validate(), RingError::none);
        EXPECT_TRUE(std::ranges::equal(fixture::ring(Blob{memory}, sizes, 0),
                                       fixture::ring(Blob{original}, sizes, 0)));
        for (auto index : {0u, 1u}) {
            const auto reader = rings.buffer(index);
            ASSERT_TRUE(reader);
            const auto record = reader->first();
            ASSERT_TRUE(record);
            EXPECT_EQ(record->offset, 0u);
            EXPECT_EQ(record->record.counter(), index + 1);
            EXPECT_EQ(record->record.message(), index ? "B" : "A");
        }
    }


    TEST(CollectionRecoveryTest, ExhaustedCrcBudgetPreservesGoodRecord)
    {
        const Counters sizes{header + 12 * stride};
        Memory memory(*RingBuffers::required_size(sizes));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);

        auto region = fixture::ring(MutableBlob{memory}, sizes, 0);
        auto data = fixture::records(region);

        // Ten overlapping false candidates claim the entire remaining tail.
        for (std::size_t offset = 0; offset < 10 * stride; offset += stride) {
            const RecordHeader candidate{
                .signature = RecordHeader::signature_v8,
                .counter = 1,
                .message_size = static_cast<message_size_t>(11 * stride - offset)
            };
            write_header(data.subspan(offset), candidate);
        }

        ASSERT_TRUE(write_record(data.subspan(10 * stride), 7, 0, 0, {.message = "ok"}));
        fixture::erase_states(region);
        EXPECT_EQ(RingBuffer{region}.repair().error, RingError::recovery_failed);
        const auto result = rings.repair();
        ASSERT_TRUE(result);
        EXPECT_EQ(result.counter, 7u);
        EXPECT_EQ(result.recovered, 1u);
        const auto surviving = rings.buffer(0)->first();
        ASSERT_TRUE(surviving);
        EXPECT_EQ(surviving->record.message(), "ok");
        EXPECT_EQ(surviving->offset, 10 * stride);
        EXPECT_EQ(surviving->record.prev(), 0u);
        EXPECT_EQ(surviving->record.next(), 0u);
        EXPECT_EQ(rings.buffer(0)->begin().cursor().offset, 10 * stride);
        EXPECT_EQ(rings.buffer(0)->rbegin().cursor().offset, 10 * stride);
        EXPECT_EQ(rings.buffer(0)->next(*surviving)->offset, surviving->offset);
        EXPECT_EQ(rings.buffer(0)->prev(*surviving)->offset, surviving->offset);
        EXPECT_EQ(rings.write(0, {}).counter, 8u);
    }


    TEST_F(CollectionTest, MultipleDamagedRingsAndHoles)
    {
        for (auto index : {3, 4, 3, 4, 3, 4, 3, 4, 4})
            ASSERT_TRUE(rings.write(index, {}));

        const auto fourth = fixture::start(sizes, 3) + RingState::serialized_size;
        const auto fifth = fixture::start(sizes, 4) + RingState::serialized_size;
        memory[fourth + 8] ^= std::byte{1};
        memory[fourth + stride + 68] ^= std::byte{1};
        memory[fifth + stride + 68] ^= std::byte{1};
        memory[fifth + 3 * stride + 68] ^= std::byte{1};
        fixture::erase_counters(memory);

        EXPECT_NE(rings.validate(), RingError::none);
        const auto repaired = rings.repair();
        ASSERT_TRUE(repaired);
        EXPECT_EQ(repaired.buffers, 5u);
        EXPECT_EQ(repaired.recovered, 6u);
        EXPECT_EQ(repaired.discarded, 3u);
        EXPECT_EQ(repaired.counter, 9u);
        const auto fourth_reader = rings.buffer(3);
        const auto fifth_reader = rings.buffer(4);
        ASSERT_TRUE(fourth_reader);
        ASSERT_TRUE(fifth_reader);
        EXPECT_EQ(collect(*fourth_reader), (Counters{1, 5, 7}));
        EXPECT_EQ(collect(*fifth_reader), (Counters{2, 6, 9}));
        EXPECT_EQ(collect(*fourth_reader | std::views::reverse), (Counters{7, 5, 1}));
        EXPECT_EQ(collect(*fifth_reader | std::views::reverse), (Counters{9, 6, 2}));
        EXPECT_EQ(collect(fourth_reader->newest_first()), (Counters{7, 5, 1}));
        EXPECT_EQ(collect(fifth_reader->newest_first()), (Counters{9, 6, 2}));
        EXPECT_EQ(collect(fifth_reader->after(3)), (Counters{6, 9}));

        const auto before = memory;
        EXPECT_TRUE(rings.repair());
        EXPECT_EQ(memory, before);
        EXPECT_EQ(rings.write(0, {}).counter, 10u);
    }


    TEST_F(CollectionTest, CounterOrderingIsLocal)
    {
        ASSERT_TRUE(rings.write(0, {}));
        ASSERT_TRUE(rings.write(1, {}));

        const auto offset = fixture::start(sizes, 1) + RingState::serialized_size;
        auto data = MutableBlob{memory}.subspan(offset, 2 * stride);
        ASSERT_TRUE(write_record(data, 1, 0, 0, {}));

        const auto before = memory;
        EXPECT_EQ(rings.validate(), RingError::none);
        ASSERT_TRUE(rings.repair());
        EXPECT_EQ(memory, before);
        EXPECT_EQ(rings.write(1, {}).counter, 3u);

        ASSERT_TRUE(write_record(data.subspan(stride), 1, stride, stride, {}));
        EXPECT_EQ(rings.validate(), RingError::corrupted_record);
        const auto ambiguous = memory;
        EXPECT_EQ(rings.repair().error, RingError::corrupted_record);
        EXPECT_EQ(memory, ambiguous);
    }

    TEST_F(CollectionTest, FallbackIsBoundToCurrentPartitionGeneration)
    {
        const auto first = memory;
        auto second = fixture::metadata;
        ++second.storage_uuid.high;
        ASSERT_EQ(rings.initialize(sizes, second), RingError::none);
        ASSERT_TRUE(rings.write(1, {.message = "new"}));
        const auto healthy = memory;
        for (auto side : {0, 1}) {
            auto config = storage::config_bytes(MutableBlob{memory}, side);
            EXPECT_EQ(read_at<std::uint64_t>(config, storage::Config::Layout::offset<&storage::Config::generation>()), 2u);
            std::ranges::copy(storage::config_bytes(Blob{first}, side), config.begin());
        }
        const auto stale = memory;
        EXPECT_FALSE(rings.repair());
        auto wrong = sizes;
        std::swap(wrong[1], wrong[2]);
        EXPECT_EQ(rings.repair(wrong).error, RingError::invalid_configuration);
        EXPECT_EQ(memory, stale);
        ASSERT_TRUE(rings.repair(sizes).configuration_restored);
        EXPECT_EQ(memory, healthy);
        EXPECT_EQ(rings.metadata(), second);
    }


    TEST_F(CollectionTest, RejectShortVersionFourConfigurationAtEitherEdge)
    {
        for (auto side : {0, 1}) {
            Memory previous(memory.size());
            auto config = storage::block(MutableBlob{previous}, side, 0, 40);
            write_at(config, 0, std::uint64_t{0x045445535657474CULL});
            write_at(config, 36, crc32(config.first(36)));
            const auto saved = previous;
            RingBuffers old{previous};
            EXPECT_EQ(old.validate(), RingError::unsupported_version);
            EXPECT_EQ(old.repair(sizes).error, RingError::unsupported_version);
            EXPECT_EQ(previous, saved);
        }
    }


    TEST_F(CollectionTest, UnknownHeaderVersionsAreNotRepaired)
    {
        const auto healthy = memory;
        for (auto side : {0, 1}) {
            const auto check = [&]<class Header>(MutableBlob bytes) {
                EXPECT_EQ(bytes[7], std::byte{8});
                for (auto version : {std::byte{5}, std::byte{6}, std::byte{7}, std::byte{9}}) {
                    bytes[7] = version;
                    fixture::checksum<Header>(bytes);
                    const auto before = memory;
                    EXPECT_EQ(rings.validate(), RingError::unsupported_version);
                    EXPECT_EQ(rings.repair(sizes).error, RingError::unsupported_version);
                    EXPECT_EQ(memory, before);
                    std::ranges::copy(healthy, memory.begin());
                }
            };
            auto bytes = MutableBlob{memory};
            check.operator()<storage::Config>(storage::config_bytes(bytes, side));
            check.operator()<storage::Global>(storage::state_bytes(bytes, side));
            check.operator()<storage::Metadata>(storage::metadata_bytes(bytes, side));
            auto ring = fixture::ring(bytes, sizes, 1);
            check.operator()<RingState>(ring.subspan(RingHeader::offset(ring.size(), side),
                                                     RingState::serialized_size));
        }
    }


    TEST_F(CollectionTest, GlobalWatermarkCannotLag)
    {
        const auto initial = memory;
        ASSERT_TRUE(rings.write(2, {}));
        for (auto side : {0, 1})
            std::ranges::copy(storage::state_bytes(Blob{initial}, side),
                              storage::state_bytes(MutableBlob{memory}, side).begin());
        EXPECT_EQ(rings.validate(), RingError::invalid_state);
        ASSERT_TRUE(rings.repair());
        EXPECT_EQ(rings.counter(), 1u);
    }


    TEST(CollectionRecoveryTest, EveryByteAndRandomMemory)
    {
        const Counters sizes{minimum + 1, minimum + 2};
        const auto length = *RingBuffers::required_size(sizes);
        Memory original(length + 2, std::byte{0xAA});
        RingBuffers rings{MutableBlob{original}.subspan(1, length)};
        ASSERT_EQ(rings.initialize(sizes, fixture::metadata), RingError::none);
        ASSERT_TRUE(rings.write(0, {.message = "x"}));
        ASSERT_TRUE(rings.write(1, {.message = "yy"}));

        for (std::size_t index = 1; index <= length; ++index) {
            SCOPED_TRACE(index);
            auto copy = original;
            copy[index] ^= std::byte{1};
            RingBuffers restored{MutableBlob{copy}.subspan(1, length)};
            const auto repaired = restored.repair();
            ASSERT_TRUE(repaired);
            EXPECT_EQ(repaired.counter, 2u);
            EXPECT_GE(repaired.recovered, 1u);
            EXPECT_EQ(restored.validate(), RingError::none);
            const auto healthy = copy;
            ASSERT_TRUE(restored.repair());
            EXPECT_EQ(copy, healthy);
            ASSERT_EQ(restored.write(0, {}).counter, 3u);
            EXPECT_EQ(copy.front(), original.front());
            EXPECT_EQ(copy.back(), original.back());
        }

        std::mt19937 random{12345};

        for (int trial = 0; trial < 100; ++trial) {
            Memory bytes(length);

            for (auto& value : bytes)
                value = static_cast<std::byte>(random());

            RingBuffers random_rings{bytes};
            EXPECT_EQ(random_rings.repair().error, RingError::configuration_lost);
            const auto original_bytes = bytes;
            EXPECT_EQ(random_rings.repair(sizes).error, RingError::metadata_lost);
            EXPECT_EQ(bytes, original_bytes);
            ASSERT_EQ(random_rings.initialize(sizes, fixture::metadata), RingError::none);
            ASSERT_TRUE(random_rings.write(1, {}));
        }
    }


    TEST_F(CollectionTest, RandomizedIndependentModel)
    {
        std::mt19937 random{0x123456};
        std::array<std::deque<counter_t>, 5> queues;

        for (counter_t number = 1; number <= 10000; ++number) {
            const auto index = random() % sizes.size();
            auto& queue = queues[index];
            const auto level = static_cast<Severity>(number % severity_count);
            const auto result = rings.write(index, {.severity = level, .pid = number, .tid = index});
            ASSERT_TRUE(result);
            ASSERT_EQ(result.counter, number);

            queue.push_back(number);

            if (queue.size() > index + 1)
                queue.pop_front();

            if (number % 25)
                continue;

            for (std::size_t ring = 0; ring < queues.size(); ++ring) {
                const auto reader = rings.buffer(ring);
                ASSERT_TRUE(reader);
                const auto& events = queues[ring];
                const Counters forward(events.begin(), events.end());
                const Counters reverse(events.rbegin(), events.rend());

                EXPECT_EQ(collect(*reader), forward);
                EXPECT_EQ(collect(*reader | std::views::reverse), reverse);
                EXPECT_EQ(collect(reader->oldest_first()), forward);
                EXPECT_EQ(collect(reader->newest_first()), reverse);

                for (const auto& record : *reader) {
                    EXPECT_EQ(record.severity(), static_cast<Severity>(record.counter() % severity_count));
                    EXPECT_EQ(record.pid(), record.counter());
                    EXPECT_EQ(record.tid(), ring);
                }
            }
        }

        EXPECT_EQ(rings.validate(), RingError::none);
    }


} // namespace logweaver::impl
