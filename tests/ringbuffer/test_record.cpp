// File: tests/ringbuffer/test_record.cpp
// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include "../../src/ringbuffer/record.hpp"

#include <algorithm>
#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <type_traits>
#include <vector>


namespace logweaver::impl {

    namespace {

        using Header = RecordHeader;
        using Layout = Header::Layout;

        constexpr auto header_size = Header::serialized_size;

        static_assert(sizeof(Record) == sizeof(Blob));
        static_assert(std::is_trivially_copyable_v<Record>);
        static_assert(std::same_as<decltype(std::declval<Record>().raw()), Blob>);


        class RecordTest : public ::testing::Test {

        protected:

            static constexpr counter_t counter = 123456789;

            static constexpr offset_t prev = 100;
            static constexpr offset_t next = 500;

            static constexpr timestamp_t time_base = 1234567890123ULL;
            static constexpr timestamp_t monotonic_ns = 1234567890456ULL;

            std::array<std::byte, 8> blob{
                std::byte{0x00},
                std::byte{0x01},
                std::byte{0x02},
                std::byte{0x03},
                std::byte{0x7F},
                std::byte{0x80},
                std::byte{0xFE},
                std::byte{0xFF}
            };

            LogEntry entry{
                .severity = Severity::warning,
                .time_base = time_base,
                .monotonic_ns = monotonic_ns,
                .pid = 1234,
                .tid = 5678,
                .hostname = "station",
                .process = "worker",
                .tag = "network.receive",
                .message = "Packet received",
                .format = "binary",
                .blob = blob
            };

            std::array<std::byte, 1024> buffer{};


            [[nodiscard]]
            bool write()
            {
                return write_record(
                    buffer,
                    counter,
                    prev,
                    next,
                    entry
                );
            }


            [[nodiscard]]
            std::optional<Record> read() const
            {
                return read_record(buffer);
            }
        };


        void expect_equal(const Record& a, const LogEntry& b)
        {
            EXPECT_EQ(a.severity(), b.severity);
            EXPECT_EQ(a.time_base(), b.time_base);
            EXPECT_EQ(a.monotonic_ns(), b.monotonic_ns);
            EXPECT_EQ(a.pid(), b.pid);
            EXPECT_EQ(a.tid(), b.tid);
            EXPECT_EQ(a.hostname(), b.hostname);
            EXPECT_EQ(a.process(), b.process);
            EXPECT_EQ(a.tag(), b.tag);
            EXPECT_EQ(a.message(), b.message);
            EXPECT_EQ(a.format(), b.format);

            EXPECT_TRUE(std::ranges::equal(a.blob(), b.blob));
        }

    } // namespace


    TEST(RecordLayoutTest, SerializedSize)
    {
        EXPECT_EQ(header_size * CHAR_BIT, 824u);
    }


    TEST(RecordLayoutTest, FieldOffsets)
    {
        EXPECT_EQ(Layout::offset<&Header::signature>() * CHAR_BIT, 0u);
        EXPECT_EQ(Layout::offset<&Header::prev>() * CHAR_BIT, 64u);
        EXPECT_EQ(Layout::offset<&Header::prev_inv>() * CHAR_BIT, 128u);
        EXPECT_EQ(Layout::offset<&Header::next>() * CHAR_BIT, 192u);
        EXPECT_EQ(Layout::offset<&Header::next_inv>() * CHAR_BIT, 256u);
        EXPECT_EQ(Layout::offset<&Header::crc>() * CHAR_BIT, 320u);
        EXPECT_EQ(Layout::offset<&Header::counter>() * CHAR_BIT, 352u);
        EXPECT_EQ(Layout::offset<&Header::time_base>() * CHAR_BIT, 416u);
        EXPECT_EQ(Layout::offset<&Header::monotonic_ns>() * CHAR_BIT, 480u);
        EXPECT_EQ(Layout::offset<&Header::pid>() * CHAR_BIT, 544u);
        EXPECT_EQ(Layout::offset<&Header::tid>() * CHAR_BIT, 608u);
        EXPECT_EQ(Layout::offset<&Header::message_size>() * CHAR_BIT, 672u);
        EXPECT_EQ(Layout::offset<&Header::blob_size>() * CHAR_BIT, 704u);
        EXPECT_EQ(Layout::offset<&Header::hostname_size>() * CHAR_BIT, 736u);
        EXPECT_EQ(Layout::offset<&Header::process_size>() * CHAR_BIT, 752u);
        EXPECT_EQ(Layout::offset<&Header::tag_size>() * CHAR_BIT, 768u);
        EXPECT_EQ(Layout::offset<&Header::format_size>() * CHAR_BIT, 784u);
        EXPECT_EQ(Layout::offset<&Header::utc_offset_minutes>(), 101u);
        EXPECT_EQ(Layout::offset<&Header::severity>() * CHAR_BIT, 800u);
    }


    TEST(RecordLayoutTest, VisitorOrder)
    {
        Header h{};

        std::uint64_t value{};

        Layout::visit(h, [&](auto& field) {
            using T = std::remove_reference_t<decltype(field)>;

            field = static_cast<T>(++value);
        });

        EXPECT_EQ(value, 19u);

        EXPECT_EQ(h.signature, 1u);
        EXPECT_EQ(h.prev, 2u);
        EXPECT_EQ(h.prev_inv, 3u);
        EXPECT_EQ(h.next, 4u);
        EXPECT_EQ(h.next_inv, 5u);
        EXPECT_EQ(h.crc, 6u);
        EXPECT_EQ(h.counter, 7u);
        EXPECT_EQ(h.time_base, 8u);
        EXPECT_EQ(h.monotonic_ns, 9u);
        EXPECT_EQ(h.pid, 10u);
        EXPECT_EQ(h.tid, 11u);
        EXPECT_EQ(h.message_size, 12u);
        EXPECT_EQ(h.blob_size, 13u);
        EXPECT_EQ(h.hostname_size, 14u);
        EXPECT_EQ(h.process_size, 15u);
        EXPECT_EQ(h.tag_size, 16u);
        EXPECT_EQ(h.format_size, 17u);
        EXPECT_EQ(h.severity, 18u);
        EXPECT_EQ(h.utc_offset_minutes, 19);
    }


    TEST(RecordCrcTest, StandardVector)
    {
        if constexpr (CHAR_BIT != 8)
            GTEST_SKIP();

        EXPECT_EQ(
            crc32(as_blob("123456789")),
            0xCBF43926u
        );
    }


    TEST(RecordCrcTest, Empty)
    {
        EXPECT_EQ(crc32({}), 0u);
    }


    TEST_F(RecordTest, SeverityEncodingAndInvalidValues)
    {
        constexpr std::array levels{Severity::trace, Severity::debug, Severity::info, Severity::warning,
                                    Severity::error, Severity::critical, Severity::fatal, Severity::system};
        constexpr auto offset = Layout::offset<&Header::severity>();
        static_assert(levels.size() == severity_count);
        EXPECT_EQ(LogEntry{}.severity, Severity::info);

        for (std::size_t i = 0; i < levels.size(); ++i) {
            entry.severity = levels[i];
            ASSERT_TRUE(write());
            EXPECT_EQ(buffer[offset], static_cast<std::byte>(i));
            const auto record = read();
            ASSERT_TRUE(record);
            expect_equal(*record, entry);
            EXPECT_TRUE(check_integrity(*record));
        }

        const auto saved = buffer;
        const auto length = encoded_size(entry);
        ASSERT_TRUE(length);
        for (auto value : {8, 255}) {
            buffer = saved;
            entry.severity = static_cast<Severity>(value);
            EXPECT_FALSE(encoded_size(entry));
            EXPECT_FALSE(write());
            EXPECT_EQ(buffer, saved);

            // An unknown level is invalid even with a matching checksum.
            buffer[offset] = static_cast<std::byte>(value);
            write_at(buffer, Layout::offset<&Header::crc>(),
                     crc32(Blob{buffer}.first(*length).subspan(Layout::offset<&Header::counter>())));
            EXPECT_FALSE(read());
        }
    }


    TEST_F(RecordTest, RejectsAbsoluteLinkFormat)
    {
        ASSERT_TRUE(write());
        EXPECT_EQ(buffer[7], std::byte{8});
        buffer[7] = std::byte{7};
        EXPECT_FALSE(read());
        buffer[7] = std::byte{6};
        EXPECT_FALSE(read());
        buffer[7] = std::byte{5};
        EXPECT_FALSE(has_signature(buffer));
        EXPECT_FALSE(read());
    }


    TEST_F(RecordTest, RoundTrip)
    {
        ASSERT_TRUE(write());

        const auto record = read();

        ASSERT_TRUE(record);

        EXPECT_EQ(record->signature(), Header::signature_v8);
        EXPECT_EQ(record->prev(), prev);
        EXPECT_EQ(record->prev_inv(), ~prev);
        EXPECT_EQ(record->next(), next);
        EXPECT_EQ(record->next_inv(), ~next);
        EXPECT_EQ(record->counter(), counter);
        EXPECT_EQ(record->time_base(), time_base);
        EXPECT_EQ(record->monotonic_ns(), monotonic_ns);
        EXPECT_EQ(record->pid(), entry.pid);
        EXPECT_EQ(record->tid(), entry.tid);
        EXPECT_EQ(record->hostname_size(), entry.hostname.size());
        EXPECT_EQ(record->process_size(), entry.process.size());
        EXPECT_EQ(record->message_size(), entry.message.size());
        EXPECT_EQ(record->format_size(), entry.format.size());
        EXPECT_EQ(record->tag_size(), entry.tag.size());
        EXPECT_EQ(record->blob_size(), entry.blob.size());
        EXPECT_EQ(record->size(), encoded_size(entry));

        EXPECT_TRUE(record->valid_links());

        expect_equal(*record, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, EmptyRecord)
    {
        entry = {};

        ASSERT_TRUE(write());

        const auto record = read();

        ASSERT_TRUE(record);

        EXPECT_EQ(record->size(), header_size);

        expect_equal(*record, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, Utf8)
    {
        entry = LogEntry{
            .hostname = "машина",
            .process = "תהליך",
            .tag = "сеть",
            .message = "Привет, мир! שלום עולם!",
            .format = "строка"
        };

        ASSERT_TRUE(write());

        const auto record = read();

        ASSERT_TRUE(record);

        expect_equal(*record, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, EmbeddedNulls)
    {
        entry = LogEntry{
            .hostname = std::string_view{"H\0S", 3},
            .process = std::string_view{"P\0R", 3},
            .tag = std::string_view{"A\0B", 3},
            .message = std::string_view{"C\0D", 3},
            .format = std::string_view{"E\0F", 3},
            .blob = blob
        };

        ASSERT_TRUE(write());

        const auto record = read();

        ASSERT_TRUE(record);

        expect_equal(*record, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, MaximumIntegers)
    {
        constexpr auto maximum =
            std::numeric_limits<std::uint64_t>::max();

        entry.time_base = maximum;
        entry.monotonic_ns = maximum;
        entry.pid = maximum;
        entry.tid = maximum;

        ASSERT_TRUE(write_record(
            buffer,
            maximum,
            maximum,
            maximum,
            entry
        ));

        const auto record = read();

        ASSERT_TRUE(record);

        expect_equal(*record, entry);
        EXPECT_EQ(record->counter(), maximum);
        EXPECT_EQ(record->prev_inv(), 0u);
        EXPECT_EQ(record->next_inv(), 0u);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, LittleEndian)
    {
        if constexpr (CHAR_BIT != 8)
            GTEST_SKIP();

        ASSERT_TRUE(write_record(
            buffer,
            0x0102030405060708ULL,
            prev,
            next,
            entry
        ));

        for (std::size_t i = 0; i < 8; ++i)
            EXPECT_EQ(
                buffer[44 + i],
                static_cast<std::byte>(8 - i)
            );
    }


    TEST_F(RecordTest, EncodedSize)
    {
        const auto size = encoded_size(entry);

        ASSERT_TRUE(size);

        EXPECT_EQ(
            *size,
            header_size +
            entry.hostname.size() +
            entry.process.size() +
            entry.tag.size() +
            entry.message.size() +
            entry.format.size() +
            entry.blob.size()
        );
    }


    TEST_F(RecordTest, ExactFit)
    {
        const auto size = encoded_size(entry);

        ASSERT_TRUE(size);

        std::vector<std::byte> bytes(*size);

        ASSERT_TRUE(write_record(
            bytes,
            counter,
            prev,
            next,
            entry
        ));

        const auto record = read_record(bytes);

        ASSERT_TRUE(record);

        expect_equal(*record, entry);
        EXPECT_EQ(record->blob().data() + record->blob().size(), bytes.data() + bytes.size());
        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, RawContainsExactlyOneIndependentRecord)
    {
        ASSERT_TRUE(write());
        const auto length = encoded_size(entry);
        ASSERT_TRUE(length);
        auto following = MutableBlob{buffer}.subspan(*length);
        ASSERT_TRUE(write_record(following, counter + 1, 0, 0, {}));

        const auto record = read();
        ASSERT_TRUE(record);
        EXPECT_EQ(record->raw().data(), buffer.data());
        ASSERT_EQ(record->raw().size(), *length);
        EXPECT_EQ(record->raw().data() + record->size(), following.data());
        const auto bytes = record->raw();
        const std::vector<std::byte> owned(bytes.begin(), bytes.end());
        buffer.fill(std::byte{});

        const auto restored = read_record(owned);
        ASSERT_TRUE(restored);
        EXPECT_EQ(restored->raw().data(), owned.data());
        EXPECT_EQ(restored->counter(), counter);
        EXPECT_EQ(restored->prev(), prev);
        EXPECT_EQ(restored->next(), next);
        EXPECT_TRUE(overlaps(owned, as_blob(restored->message())));
        EXPECT_TRUE(overlaps(owned, restored->blob()));
        expect_equal(*restored, entry);
        EXPECT_TRUE(check_integrity(*restored));
    }


    TEST_F(RecordTest, RejectsOversizedFieldLengths)
    {
        ASSERT_TRUE(write());
        for (auto offset : {Layout::offset<&Header::hostname_size>(),
                            Layout::offset<&Header::process_size>(),
                            Layout::offset<&Header::tag_size>(),
                            Layout::offset<&Header::format_size>()}) {
            auto copy = buffer;
            write_at(copy, offset, std::numeric_limits<string_size_t>::max());
            EXPECT_FALSE(read_record(copy));
        }

        write_at(buffer, Layout::offset<&Header::message_size>(),
                 std::numeric_limits<message_size_t>::max());
        EXPECT_FALSE(read());
        write_at(buffer, Layout::offset<&Header::blob_size>(),
                 std::numeric_limits<blob_size_t>::max());
        EXPECT_FALSE(read());
        write_at(buffer, Layout::offset<&Header::message_size>(), message_size_t{});
        EXPECT_FALSE(read());
    }


    TEST_F(RecordTest, InsufficientDestination)
    {
        buffer.fill(std::byte{0xAA});

        const auto original = buffer;

        const auto size = encoded_size(entry);

        ASSERT_TRUE(size);

        for (std::size_t i = 0; i < *size; ++i) {
            SCOPED_TRACE(i);

            EXPECT_FALSE(write_record(
                MutableBlob{buffer}.first(i),
                counter,
                prev,
                next,
                entry
            ));

            EXPECT_EQ(buffer, original);
        }
    }


    TEST_F(RecordTest, TruncatedSource)
    {
        ASSERT_TRUE(write());

        const auto size = encoded_size(entry);

        ASSERT_TRUE(size);

        for (std::size_t i = 0; i < *size; ++i) {
            SCOPED_TRACE(i);

            EXPECT_FALSE(
                read_record(Blob{buffer}.first(i))
            );
        }
    }


    TEST_F(RecordTest, UnalignedAddress)
    {
        for (std::size_t i = 1; i <= 15; ++i) {
            SCOPED_TRACE(i);

            auto destination = MutableBlob{buffer}.subspan(i);

            ASSERT_TRUE(write_record(
                destination,
                counter,
                prev,
                next,
                entry
            ));

            const auto record = read_record(destination);

            ASSERT_TRUE(record);

            expect_equal(*record, entry);

            EXPECT_TRUE(check_integrity(*record));
        }
    }


    TEST_F(RecordTest, ViewsReferToOriginalMemory)
    {
        ASSERT_TRUE(write());

        const auto record = read();

        ASSERT_TRUE(record);

        auto position = buffer.data() + header_size;

        EXPECT_EQ(as_blob(record->hostname()).data(), position);
        position += entry.hostname.size();

        EXPECT_EQ(as_blob(record->process()).data(), position);
        position += entry.process.size();

        EXPECT_EQ(
            as_blob(record->tag()).data(),
            position
        );

        position += entry.tag.size();

        EXPECT_EQ(
            as_blob(record->message()).data(),
            position
        );

        position += entry.message.size();

        EXPECT_EQ(
            as_blob(record->format()).data(),
            position
        );

        position += entry.format.size();

        EXPECT_EQ(record->blob().data(), position);
    }


    TEST_F(RecordTest, Overlap)
    {
        ASSERT_TRUE(write());

        const auto record = read();

        ASSERT_TRUE(record);

        const auto original = buffer;

        EXPECT_FALSE(write_record(
            buffer,
            counter,
            prev,
            next,
            {.hostname = record->hostname(), .process = record->process(),
             .tag = record->tag(), .message = record->message(),
             .format = record->format(), .blob = record->blob()}
        ));

        EXPECT_EQ(buffer, original);
    }


    TEST_F(RecordTest, MetadataStringLimits)
    {
        constexpr auto limit = std::numeric_limits<string_size_t>::max();
        const std::string hostname(limit, 'H');
        const std::string process(limit, 'P');

        entry.hostname = hostname;
        entry.process = process;

        const auto size = encoded_size(entry);
        ASSERT_TRUE(size);

        std::vector<std::byte> bytes(*size + 1);
        ASSERT_TRUE(write_record(bytes, counter, prev, next, entry));

        const auto record = read_record(bytes);
        ASSERT_TRUE(record);
        expect_equal(*record, entry);
        EXPECT_TRUE(check_integrity(*record));

        const auto original = bytes;
        const std::string oversized(limit + 1, 'X');

        for (auto member : {&LogEntry::hostname, &LogEntry::process}) {
            auto invalid = entry;
            invalid.*member = oversized;
            EXPECT_FALSE(encoded_size(invalid));
            EXPECT_FALSE(write_record(bytes, counter, prev, next, invalid));
            EXPECT_EQ(bytes, original);
        }
    }


    TEST_F(RecordTest, MetadataConsistency)
    {
        ASSERT_TRUE(write());
        for (auto offset : {Layout::offset<&Header::pid>(), Layout::offset<&Header::tid>(),
                            Layout::offset<&Header::time_base>(), Layout::offset<&Header::monotonic_ns>()}) {
            auto copy = buffer;
            copy[offset] ^= std::byte{1};
            const auto changed = read_record(copy);
            ASSERT_TRUE(changed);
            EXPECT_FALSE(check_payload(*changed));
        }
    }


    TEST_F(RecordTest, OFFSET_A_ExactSignedFrame)
    {
        static_assert(header_size == 103);
        for (int minutes : {-1439, -300, 0, 60, 330, 345, 1439, -32768}) {
            entry.utc_offset_minutes = static_cast<std::int16_t>(minutes);
            ASSERT_TRUE(write());
            const auto record = read();
            ASSERT_TRUE(record);
            EXPECT_EQ(record->utc_offset_minutes(), minutes);
            EXPECT_EQ(buffer[101], std::byte(minutes & 255));
            EXPECT_EQ(buffer[102], std::byte((minutes >> 8) & 255));
            EXPECT_TRUE(check_integrity(*record));
        }
        for (int minutes : {-32767, -1440, 1440, 32767}) {
            entry.utc_offset_minutes = static_cast<std::int16_t>(minutes);
            EXPECT_FALSE(write());
            write_at(MutableBlob{buffer}, 101, entry.utc_offset_minutes);
            EXPECT_FALSE(read());
        }
    }


    TEST_F(RecordTest, MetadataCrc)
    {
        entry.utc_offset_minutes = 0;
        ASSERT_TRUE(write());

        for (auto offset : {544u, 608u, 736u, 752u, 800u, 808u, 816u, 824u, 880u}) {
            SCOPED_TRACE(offset);
            buffer[offset / CHAR_BIT] ^= std::byte{1};
            const auto record = read();
            ASSERT_TRUE(record);
            EXPECT_FALSE(check_payload(*record));
            buffer[offset / CHAR_BIT] ^= std::byte{1};
        }
    }


    TEST_F(RecordTest, StringLimits)
    {
        const std::string text(65536, 'A');

        entry.tag = text;

        EXPECT_FALSE(encoded_size(entry));

        entry.tag = {};

        entry.format = text;

        EXPECT_FALSE(encoded_size(entry));

        entry.format = {};

        entry.message = text;

        EXPECT_TRUE(encoded_size(entry));
    }


    TEST_F(RecordTest, MaximumTagAndFormat)
    {
        const std::string text(65535, 'A');

        entry.tag = text;
        entry.format = text;

        const auto size = encoded_size(entry);

        ASSERT_TRUE(size);

        std::vector<std::byte> bytes(*size);

        ASSERT_TRUE(write_record(
            bytes,
            counter,
            prev,
            next,
            entry
        ));

        const auto record = read_record(bytes);

        ASSERT_TRUE(record);

        expect_equal(*record, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, LargeBlob)
    {
        const std::vector<std::byte> bytes(
            1024 * 1024,
            std::byte{0xAB}
        );

        entry.blob = bytes;

        const auto size = encoded_size(entry);

        ASSERT_TRUE(size);

        std::vector<std::byte> destination(*size);

        ASSERT_TRUE(write_record(
            destination,
            counter,
            prev,
            next,
            entry
        ));

        const auto record = read_record(destination);

        ASSERT_TRUE(record);

        expect_equal(*record, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, UpdateLinks)
    {
        ASSERT_TRUE(write());

        const auto original = read();

        ASSERT_TRUE(original);
        const auto original_crc = original->crc();

        ASSERT_TRUE(update_prev(buffer, 123));
        ASSERT_TRUE(update_next(buffer, 456));

        const auto record = read();

        ASSERT_TRUE(record);

        EXPECT_EQ(record->prev(), 123u);
        EXPECT_EQ(record->next(), 456u);

        EXPECT_EQ(
            record->crc(),
            original_crc
        );

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, UpdateLinksChangesOnlyLinks)
    {
        ASSERT_TRUE(write());

        const auto original = buffer;

        ASSERT_TRUE(update_prev(buffer, 123));
        ASSERT_TRUE(update_next(buffer, 456));

        constexpr auto begin = 64 / CHAR_BIT;
        constexpr auto end = 320 / CHAR_BIT;

        for (std::size_t i = 0; i < buffer.size(); ++i)
            if (i < begin || i >= end)
                EXPECT_EQ(buffer[i], original[i]);
    }


    TEST_F(RecordTest, BrokenLinksPreservePayload)
    {
        ASSERT_TRUE(write());

        buffer[Layout::offset<&Header::prev>()] ^= std::byte{1};
        buffer[Layout::offset<&Header::next>()] ^= std::byte{1};

        const auto record = read();

        ASSERT_TRUE(record);

        EXPECT_FALSE(check_integrity(*record));
        EXPECT_TRUE(check_payload(*record));

        ASSERT_TRUE(update_prev(buffer, prev));
        ASSERT_TRUE(update_next(buffer, next));

        const auto restored = read();

        ASSERT_TRUE(restored);

        EXPECT_TRUE(check_integrity(*restored));
    }


    TEST_F(RecordTest, InvalidateOnlySignature)
    {
        ASSERT_TRUE(write());

        const auto original = buffer;

        ASSERT_TRUE(invalidate_record(buffer));

        EXPECT_FALSE(has_signature(buffer));
        EXPECT_FALSE(read());

        for (std::size_t i = sizeof(Header::signature);
             i < buffer.size();
             ++i)
            EXPECT_EQ(buffer[i], original[i]);
    }


    TEST_F(RecordTest, EverySingleBitCorruption)
    {
        ASSERT_TRUE(write());

        const auto size = encoded_size(entry);

        ASSERT_TRUE(size);

        auto source = MutableBlob{buffer}.first(*size);

        for (std::size_t i = 0; i < source.size(); ++i) {
            SCOPED_TRACE(i);

            for (int bit = 0; bit < CHAR_BIT; ++bit) {
                SCOPED_TRACE(bit);

                const auto mask = std::byte{1} << bit;

                source[i] ^= mask;

                const auto record = read_record(source);

                if (record)
                    EXPECT_FALSE(check_integrity(*record));

                source[i] ^= mask;
            }
        }
    }


    TEST_F(RecordTest, RandomizedRoundTrip)
    {
        std::mt19937_64 random{0x12345678};

        std::uniform_int_distribution<std::size_t> length(0, 128);

        const auto random_string = [&] {
            std::string result(length(random), '\0');

            for (auto& ch : result)
                ch = static_cast<char>(random() & 0xFFu);

            return result;
        };

        for (std::size_t i = 0; i < 10000; ++i) {
            SCOPED_TRACE(i);

            const auto tag = random_string();
            const auto message = random_string();
            const auto format = random_string();
            const auto bytes = random_string();

            const LogEntry input{
                .tag = tag,
                .message = message,
                .format = format,
                .blob = as_blob(bytes)
            };

            const auto p = random();
            const auto n = random();
            const auto c = random();

            ASSERT_TRUE(write_record(
                buffer,
                c,
                p,
                n,
                input
            ));

            const auto record = read();

            ASSERT_TRUE(record);

            EXPECT_EQ(record->prev(), p);
            EXPECT_EQ(record->next(), n);
            EXPECT_EQ(record->counter(), c);

            expect_equal(*record, input);

            EXPECT_TRUE(check_integrity(*record));
        }
    }


} // namespace logweaver::impl
