// File: tests/ringbuffer/test_ringbuffers.cpp
#include <gtest/gtest.h>

#include "../../src/ringbuffer/ringbuffers.hpp"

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
                minimum, header + 200, header + 300, header + 400, header + 500
            };

            Memory memory = Memory(*RingBuffers::required_size(sizes));
            RingBuffers rings{memory};


            void SetUp() override
            {
                ASSERT_EQ(rings.initialize(sizes), RingError::none);
            }
        };

    } // namespace


    TEST(CollectionConfigTest, RejectBeforeMutation)
    {
        Memory memory(500, std::byte{0xAB});
        const auto original = memory;
        RingBuffers rings{memory};

        for (const Counters& sizes : {Counters{}, Counters{0}, Counters{minimum - 1},
                                      Counters{minimum, maximum}, Counters{maximum}}) {
            EXPECT_FALSE(RingBuffers::required_size(sizes));
            EXPECT_EQ(rings.initialize(sizes), RingError::invalid_configuration);
            EXPECT_EQ(memory, original);
        }

        EXPECT_EQ(rings.initialize(Counters{501}), RingError::buffer_too_small);
        EXPECT_EQ(memory, original);
    }


    TEST(CollectionConfigTest, MinimumUnalignedAndRelocated)
    {
        const Counters sizes{minimum};
        const auto length = *RingBuffers::required_size(sizes);
        ASSERT_EQ(length, 160 + minimum);

        Memory memory(length + 2, std::byte{0x5A});
        auto bytes = MutableBlob{memory}.subspan(1, length);
        RingBuffers rings{bytes};
        ASSERT_EQ(rings.initialize(sizes), RingError::none);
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


    TEST_F(CollectionTest, IndependentGapsAndTime)
    {
        constexpr std::array<std::size_t, 9> order{2, 3, 3, 4, 2, 4, 4, 3, 2};

        for (std::size_t index = 0; index < order.size(); ++index) {
            const auto result = rings.write(order[index], {.sort_time = index % 3});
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
        EXPECT_EQ(reader->find_after_time(1)->record.counter(), 9u);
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
            ASSERT_TRUE(rings.write(target ? 4 : 0, {.sort_time = 7}));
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


    TEST(CollectionIteratorTest, TakeLastHundredFromLongerHistory)
    {
        const Counters sizes{header + 120 * RecordHeader::serialized_size};
        Memory memory(*RingBuffers::required_size(sizes));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(sizes), RingError::none);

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
            .utc_time = 100, .sort_time = 7, .pid = 10, .tid = 20,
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
        EXPECT_EQ(saved.utc_time(), 100u);
        EXPECT_EQ(saved.sort_time(), 7u);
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
        ASSERT_TRUE(rings.write(4, {.sort_time = 1, .message = "first"}));
        const auto second = rings.write(4, {.sort_time = 7, .tag = "network", .message = "abc"});
        ASSERT_TRUE(second);
        ASSERT_TRUE(rings.write(4, {.sort_time = 2, .message = "last"}));

        const auto reader = *rings.buffer(4);
        auto data = MutableBlob{memory}.last(reader.capacity());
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
        const auto by_time = reader.find_after_time(1);
        ASSERT_TRUE(by_time);
        EXPECT_EQ(by_time->offset, second.offset);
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
        auto data = MutableBlob{memory}.last(reader.capacity());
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

        auto data = MutableBlob{memory}.last(sizes.back() - header);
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

        auto state = MutableBlob{memory}.last(sizes.back()).first(RingState::serialized_size);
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
        auto middle = MutableBlob{memory}.last(reader.capacity()).subspan(2 * length);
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
        ASSERT_TRUE(write_record(middle, maximum, length, 3 * length, {}));
        EXPECT_EQ(collect(reader.oldest_first()), (Counters{1, 2}));
        EXPECT_EQ(collect(reader.newest_first()), (Counters{5, 4}));
        EXPECT_NE(reader.after(2).begin().error(), RingError::none);
    }


    TEST_F(CollectionTest, BoundedCorruption)
    {
        for (int number = 0; number < 5; ++number)
            ASSERT_TRUE(rings.write(4, {}));

        const auto healthy = memory;
        const auto base = memory.size() - sizes[4] + header;

        for (auto offset : {8u, 24u, 108u, 124u, 208u, 224u, 408u, 424u}) {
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

        auto middle = MutableBlob{memory}.subspan(base + 200);
        ASSERT_TRUE(update_next(middle, maximum));
        EXPECT_NE(rings.validate(), RingError::none);
        EXPECT_EQ(collect(*rings.buffer(4)), (Counters{1, 2}));

        ASSERT_TRUE(update_next(middle, 100));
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


    TEST_F(CollectionTest, ReciprocalCycleShorterThanStoredCount)
    {
        for (int number = 0; number < 5; ++number)
            ASSERT_TRUE(rings.write(4, {}));

        const auto reader = *rings.buffer(4);
        const auto oldest = reader.first();
        const auto newest = reader.last();
        ASSERT_TRUE(oldest);
        ASSERT_TRUE(newest);
        auto data = MutableBlob{memory}.last(reader.capacity());
        ASSERT_TRUE(update_next(data.subspan(oldest->offset), newest->offset));
        ASSERT_TRUE(update_prev(data.subspan(newest->offset), oldest->offset));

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
        auto data = MutableBlob{memory}.last(reader.capacity());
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
        const auto damaged = memory.size() - sizes[4];
        memory[damaged + header + RecordHeader::serialized_size] ^= std::byte{1};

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

        EXPECT_TRUE(std::equal(memory.begin() + 320 + minimum, memory.end(),
                               before.begin() + 320 + minimum));
        EXPECT_EQ(collect(*rings.buffer(0)), Counters{1002});
        EXPECT_EQ(collect(*rings.buffer(1)), Counters{1});
        EXPECT_EQ(collect(*rings.buffer(4)), Counters{2});
        EXPECT_EQ(rings.validate(), RingError::none);
    }


    TEST_F(CollectionTest, GlobalCopiesAndOverflow)
    {
        ASSERT_TRUE(rings.write(0, {}));

        for (auto offset : {64, 92}) {
            memory[offset] ^= std::byte{1};
            EXPECT_FALSE(rings.counter());
            ASSERT_TRUE(rings.repair().state_reconstructed);
            EXPECT_EQ(rings.counter(), 1u);
        }

        for (auto offset : {64, 92}) {
            auto bytes = MutableBlob{memory}.subspan(offset, 28);
            write_at(bytes, 8, maximum);
            write_at(bytes, 16, maximum);
            write_at(bytes, 24, crc32(bytes.first(24)));
        }

        const auto before = memory;
        EXPECT_EQ(rings.write(1, {}).error, RingError::counter_overflow);
        EXPECT_EQ(memory, before);
    }


    TEST_F(CollectionTest, AfterNearCounterLimit)
    {
        for (auto offset : {64, 92}) {
            auto bytes = MutableBlob{memory}.subspan(offset, 28);
            write_at(bytes, 8, maximum - 3);
            write_at(bytes, 16, maximum - 3);
            write_at(bytes, 24, crc32(bytes.first(24)));
        }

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


    TEST_F(CollectionTest, ConfigurationLossAndVersion)
    {
        ASSERT_TRUE(rings.write(2, {}));
        const auto healthy = memory;

        memory[120] ^= std::byte{1};
        ASSERT_TRUE(rings.repair().configuration_restored);
        EXPECT_EQ(memory, healthy);

        std::fill_n(memory.begin(), 64, std::byte{});
        const auto damaged = memory;
        EXPECT_EQ(rings.repair().error, RingError::configuration_lost);
        EXPECT_EQ(memory, damaged);
        ASSERT_TRUE(rings.repair(sizes));
        EXPECT_EQ(memory, healthy);

        memory[7] = std::byte{2};
        write_at(memory, 28, crc32(Blob{memory}.first(28)));
        EXPECT_EQ(rings.validate(), RingError::unsupported_version);
        EXPECT_EQ(rings.repair(sizes).error, RingError::unsupported_version);
    }


    TEST_F(CollectionTest, RejectWrongFallbackAndOverlap)
    {
        memory[120] ^= std::byte{1};
        memory[220] ^= std::byte{1};
        auto wrong = sizes;
        std::swap(wrong[0], wrong[1]);
        const auto damaged = memory;
        EXPECT_EQ(rings.repair(wrong).error, RingError::invalid_configuration);
        EXPECT_EQ(memory, damaged);
        ASSERT_TRUE(rings.repair(sizes));

        // Make both CRC-valid descriptors point at the first ring.
        for (std::size_t copy = 0; copy < 2; ++copy) {
            auto config = MutableBlob{memory}.subspan(copy * 32, 32);
            auto table = MutableBlob{memory}.subspan(120 + copy * 100, 100);

            std::copy_n(table.begin(), 20, table.begin() + 20);
            Crc32 checksum;

            for (std::size_t offset = 0; offset < 100; offset += 20)
                checksum.append(table.subspan(offset, 16));

            write_at(config, 24, checksum.value());
            write_at(config, 28, crc32(config.first(28)));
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

        std::fill_n(memory.begin() + 64, 56, std::byte{});
        std::fill_n(memory.begin() + 320, header, std::byte{});
        const auto recovered = rings.repair();
        ASSERT_TRUE(recovered);
        EXPECT_EQ(recovered.counter, 3u);
        EXPECT_EQ(collect(*rings.buffer(0)), Counters{3});
        EXPECT_EQ(collect(*rings.buffer(1)), Counters{2});

        std::fill_n(memory.begin() + 64, 56, std::byte{});
        memory[320 + header] ^= std::byte{1};
        ASSERT_TRUE(rings.repair());
        EXPECT_TRUE(collect(*rings.buffer(0)).empty());
        EXPECT_EQ(collect(*rings.buffer(1)), Counters{2});
        EXPECT_EQ(rings.write(1, {}).counter, 4u);
    }


    TEST(CollectionRecoveryTest, ExhaustedCrcBudgetPreservesGoodRecord)
    {
        const Counters sizes{header + 1200};
        Memory memory(*RingBuffers::required_size(sizes));
        RingBuffers rings{memory};
        ASSERT_EQ(rings.initialize(sizes), RingError::none);

        auto region = MutableBlob{memory}.subspan(160);
        auto data = region.subspan(header);

        // Ten overlapping false candidates claim the entire remaining tail.
        for (std::size_t offset = 0; offset < 1000; offset += 100) {
            const RecordHeader candidate{
                .signature = RecordHeader::signature_v3,
                .counter = 1,
                .message_size = static_cast<message_size_t>(1100 - offset)
            };
            write_header(data.subspan(offset), candidate);
        }

        ASSERT_TRUE(write_record(data.subspan(1000), 7, 1000, 1000, {.message = "ok"}));
        std::fill_n(region.begin(), header, std::byte{});
        EXPECT_EQ(RingBuffer{region}.repair().error, RingError::recovery_failed);
        const auto result = rings.repair();
        ASSERT_TRUE(result);
        EXPECT_EQ(result.counter, 7u);
        EXPECT_EQ(result.recovered, 1u);
        const auto surviving = rings.buffer(0)->first();
        ASSERT_TRUE(surviving);
        EXPECT_EQ(surviving->record.message(), "ok");
        EXPECT_EQ(rings.write(0, {}).counter, 8u);
    }


    TEST_F(CollectionTest, MultipleDamagedRingsAndHoles)
    {
        for (auto index : {3, 4, 3, 4, 3, 4, 3, 4, 4})
            ASSERT_TRUE(rings.write(index, {}));

        const auto fourth = memory.size() - sizes[4] - sizes[3] + header;
        const auto fifth = memory.size() - sizes[4] + header;
        memory[fourth + 8] ^= std::byte{1};
        memory[fourth + 100 + 68] ^= std::byte{1};
        memory[fifth + 100 + 68] ^= std::byte{1};
        memory[fifth + 300 + 68] ^= std::byte{1};
        std::fill_n(memory.begin() + 64, 56, std::byte{});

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

        const auto offset = 320 + minimum + header;
        auto data = MutableBlob{memory}.subspan(offset, 200);
        ASSERT_TRUE(write_record(data, 1, 0, 0, {}));

        const auto before = memory;
        EXPECT_EQ(rings.validate(), RingError::none);
        ASSERT_TRUE(rings.repair());
        EXPECT_EQ(memory, before);
        EXPECT_EQ(rings.write(1, {}).counter, 3u);

        ASSERT_TRUE(write_record(data.subspan(100), 1, 0, 0, {}));
        EXPECT_EQ(rings.validate(), RingError::corrupted_record);
    }


    TEST_F(CollectionTest, GlobalWatermarkCannotLag)
    {
        const auto initial = memory;
        ASSERT_TRUE(rings.write(2, {}));
        std::copy_n(initial.begin() + 64, 56, memory.begin() + 64);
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
        ASSERT_EQ(rings.initialize(sizes), RingError::none);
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
            ASSERT_TRUE(random_rings.repair(sizes));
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
            const auto result = rings.write(index, {.pid = number, .tid = index});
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
                    EXPECT_EQ(record.pid(), record.counter());
                    EXPECT_EQ(record.tid(), ring);
                }
            }
        }

        EXPECT_EQ(rings.validate(), RingError::none);
    }


} // namespace logweaver::impl
