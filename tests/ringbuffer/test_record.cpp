#include <gtest/gtest.h>

#include "../../src/ringbuffer/record.hpp"

#include <algorithm>
#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <random>
#include <string>
#include <string_view>
#include <vector>


namespace logweaver::impl {

    namespace {

        using Header = RecordHeader;
        using Layout = Header::Layout;

        constexpr auto header_size = Header::serialized_size;


        // Independent bitwise reference implementation.
        // CRC-32/ISO-HDLC.

        [[nodiscard]]
        std::uint32_t reference_crc32(Blob data)
        {
            std::uint32_t crc = 0xFFFFFFFFu;

            for (auto byte : data) {
                crc ^= std::to_integer<std::uint32_t>(byte);

                for (int bit = 0; bit < CHAR_BIT; ++bit) {
                    if (crc & 1u)
                        crc = (crc >> 1) ^ 0xEDB88320u;
                    else
                        crc >>= 1;
                }
            }

            return crc ^ 0xFFFFFFFFu;
        }


        void expect_equal(const LogEntry& actual, const LogEntry& expected)
        {
            EXPECT_EQ(actual.tag, expected.tag);
            EXPECT_EQ(actual.message, expected.message);
            EXPECT_EQ(actual.format, expected.format);

            EXPECT_TRUE(std::ranges::equal(
                actual.blob,
                expected.blob
            ));
        }


        [[nodiscard]]
        std::size_t record_size(const LogEntry& entry)
        {
            return header_size +
                   entry.tag.size() +
                   entry.message.size() +
                   entry.format.size() +
                   entry.blob.size();
        }


        class RecordTest : public ::testing::Test {

        protected:

            static constexpr counter_t counter = 123456789;
            static constexpr offset_t next = 987654321;

            static constexpr timestamp_t utc_time =
                1700000000123456ULL;

            static constexpr timestamp_t sort_time =
                1700000000123789ULL;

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
                    next,
                    entry,
                    utc_time,
                    sort_time
                );
            }


            [[nodiscard]]
            std::optional<RecordView> read() const
            {
                return read_record(buffer);
            }
        };

    } // namespace


    // ------------------------------------------------------------
    // Serialized layout
    // ------------------------------------------------------------

    TEST(RecordLayoutTest, SerializedSize)
    {
        EXPECT_EQ(header_size * CHAR_BIT, 512u);
    }


    TEST(RecordLayoutTest, FieldOffsets)
    {
        EXPECT_EQ(Layout::offset<&Header::signature>() * CHAR_BIT, 0u);
        EXPECT_EQ(Layout::offset<&Header::next>() * CHAR_BIT, 64u);
        EXPECT_EQ(Layout::offset<&Header::next_inv>() * CHAR_BIT, 128u);
        EXPECT_EQ(Layout::offset<&Header::crc>() * CHAR_BIT, 192u);
        EXPECT_EQ(Layout::offset<&Header::counter>() * CHAR_BIT, 224u);
        EXPECT_EQ(Layout::offset<&Header::utc_time>() * CHAR_BIT, 288u);
        EXPECT_EQ(Layout::offset<&Header::sort_time>() * CHAR_BIT, 352u);
        EXPECT_EQ(Layout::offset<&Header::message_size>() * CHAR_BIT, 416u);
        EXPECT_EQ(Layout::offset<&Header::blob_size>() * CHAR_BIT, 448u);
        EXPECT_EQ(Layout::offset<&Header::tag_size>() * CHAR_BIT, 480u);
        EXPECT_EQ(Layout::offset<&Header::format_size>() * CHAR_BIT, 496u);
    }


    TEST(RecordLayoutTest, VisitorVisitsAllFields)
    {
        Header header{};

        std::size_t count{};

        Layout::visit(header, [&](auto&) {
            ++count;
        });

        EXPECT_EQ(count, 11u);
    }


    TEST(RecordLayoutTest, VisitorOrder)
    {
        Header header{};

        std::uint64_t value{};

        Layout::visit(header, [&](auto& field) {
            using T = std::remove_reference_t<decltype(field)>;

            field = static_cast<T>(++value);
        });

        EXPECT_EQ(header.signature, 1u);
        EXPECT_EQ(header.next, 2u);
        EXPECT_EQ(header.next_inv, 3u);
        EXPECT_EQ(header.crc, 4u);
        EXPECT_EQ(header.counter, 5u);
        EXPECT_EQ(header.utc_time, 6u);
        EXPECT_EQ(header.sort_time, 7u);
        EXPECT_EQ(header.message_size, 8u);
        EXPECT_EQ(header.blob_size, 9u);
        EXPECT_EQ(header.tag_size, 10u);
        EXPECT_EQ(header.format_size, 11u);
    }


    // ------------------------------------------------------------
    // Basic serialization
    // ------------------------------------------------------------

    TEST_F(RecordTest, WriteAndRead)
    {
        ASSERT_TRUE(write());

        const auto record = read();

        ASSERT_TRUE(record.has_value());

        const auto& header = record->header;

        EXPECT_EQ(header.signature, Header::signature_v1);
        EXPECT_EQ(header.counter, counter);
        EXPECT_EQ(header.next, next);
        EXPECT_EQ(header.next_inv, ~next);
        EXPECT_EQ(header.utc_time, utc_time);
        EXPECT_EQ(header.sort_time, sort_time);

        EXPECT_EQ(header.tag_size, entry.tag.size());
        EXPECT_EQ(header.message_size, entry.message.size());
        EXPECT_EQ(header.format_size, entry.format.size());
        EXPECT_EQ(header.blob_size, entry.blob.size());

        expect_equal(record->entry, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, EmptyEntry)
    {
        const LogEntry empty{};

        ASSERT_TRUE(write_record(buffer, 0, 0, empty));

        const auto record = read();

        ASSERT_TRUE(record.has_value());

        EXPECT_TRUE(record->entry.tag.empty());
        EXPECT_TRUE(record->entry.message.empty());
        EXPECT_TRUE(record->entry.format.empty());
        EXPECT_TRUE(record->entry.blob.empty());

        EXPECT_EQ(record->header.counter, 0u);
        EXPECT_EQ(record->header.next, 0u);
        EXPECT_EQ(record->header.next_inv, ~offset_t{0});

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, MessageOnly)
    {
        entry = LogEntry{
            .message = "Hello, world!"
        };

        ASSERT_TRUE(write());

        const auto record = read();

        ASSERT_TRUE(record.has_value());

        expect_equal(record->entry, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, BlobOnly)
    {
        entry = LogEntry{
            .blob = blob
        };

        ASSERT_TRUE(write());

        const auto record = read();

        ASSERT_TRUE(record.has_value());

        expect_equal(record->entry, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, Utf8Strings)
    {
        entry = LogEntry{
            .tag = "сеть.приём",
            .message = "Привет, мир! שלום עולם!",
            .format = "строка"
        };

        ASSERT_TRUE(write());

        const auto record = read();

        ASSERT_TRUE(record.has_value());

        expect_equal(record->entry, entry);

        EXPECT_EQ(record->header.message_size, entry.message.size());

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, EmbeddedNulls)
    {
        entry = LogEntry{
            .tag = std::string_view{"A\0B", 3},
            .message = std::string_view{"Hello\0world", 11},
            .format = std::string_view{"x\0y", 3},
            .blob = blob
        };

        ASSERT_TRUE(write());

        const auto record = read();

        ASSERT_TRUE(record.has_value());

        expect_equal(record->entry, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, MaximumIntegerValues)
    {
        constexpr auto max_counter =
            std::numeric_limits<counter_t>::max();

        constexpr auto max_offset =
            std::numeric_limits<offset_t>::max();

        constexpr auto max_time =
            std::numeric_limits<timestamp_t>::max();

        ASSERT_TRUE(write_record(
            buffer,
            max_counter,
            max_offset,
            entry,
            max_time,
            max_time
        ));

        const auto record = read();

        ASSERT_TRUE(record.has_value());

        EXPECT_EQ(record->header.counter, max_counter);
        EXPECT_EQ(record->header.next, max_offset);
        EXPECT_EQ(record->header.next_inv, 0u);
        EXPECT_EQ(record->header.utc_time, max_time);
        EXPECT_EQ(record->header.sort_time, max_time);

        EXPECT_TRUE(check_integrity(*record));
    }


    // ------------------------------------------------------------
    // Physical representation
    // ------------------------------------------------------------

    TEST_F(RecordTest, LittleEndian)
    {
        if constexpr (CHAR_BIT != 8)
            GTEST_SKIP();

        constexpr counter_t value = 0x0102030405060708ULL;

        ASSERT_TRUE(write_record(buffer, value, next, entry));

        constexpr std::array<std::byte, 8> expected{
            std::byte{0x08},
            std::byte{0x07},
            std::byte{0x06},
            std::byte{0x05},
            std::byte{0x04},
            std::byte{0x03},
            std::byte{0x02},
            std::byte{0x01}
        };

        // Fixed protocol offset, deliberately independent of Layout.

        EXPECT_TRUE(std::ranges::equal(
            Blob{buffer}.subspan(28, 8),
            expected
        ));
    }


    TEST_F(RecordTest, Signature)
    {
        if constexpr (CHAR_BIT != 8)
            GTEST_SKIP();

        ASSERT_TRUE(write());

        constexpr std::array<std::byte, 8> expected{
            std::byte{0x4C},
            std::byte{0x47},
            std::byte{0x57},
            std::byte{0x56},
            std::byte{0x52},
            std::byte{0x45},
            std::byte{0x43},
            std::byte{0x01}
        };

        EXPECT_TRUE(std::ranges::equal(
            Blob{buffer}.first(8),
            expected
        ));
    }


    TEST_F(RecordTest, PayloadOrder)
    {
        ASSERT_TRUE(write());

        auto source = Blob{buffer}.subspan(header_size);

        const auto check_string = [&](std::string_view str) {
            EXPECT_TRUE(std::ranges::equal(
                source.first(str.size()),
                std::as_bytes(std::span{str})
            ));

            source = source.subspan(str.size());
        };

        check_string(entry.tag);
        check_string(entry.message);
        check_string(entry.format);

        EXPECT_TRUE(std::ranges::equal(
            source.first(entry.blob.size()),
            entry.blob
        ));
    }


    TEST_F(RecordTest, ViewsReferToOriginalBuffer)
    {
        ASSERT_TRUE(write());

        const auto record = read();

        ASSERT_TRUE(record.has_value());

        const auto* position = buffer.data() + header_size;

        EXPECT_EQ(
            reinterpret_cast<const std::byte*>(record->entry.tag.data()),
            position
        );

        position += entry.tag.size();

        EXPECT_EQ(
            reinterpret_cast<const std::byte*>(record->entry.message.data()),
            position
        );

        position += entry.message.size();

        EXPECT_EQ(
            reinterpret_cast<const std::byte*>(record->entry.format.data()),
            position
        );

        position += entry.format.size();

        EXPECT_EQ(record->entry.blob.data(), position);
    }


    TEST_F(RecordTest, UnalignedAddress)
    {
        for (std::size_t offset = 1; offset <= 15; ++offset) {
            SCOPED_TRACE(offset);

            auto destination = MutableBlob{buffer}.subspan(offset);

            ASSERT_TRUE(write_record(
                destination,
                counter,
                next,
                entry,
                utc_time,
                sort_time
            ));

            const auto record = read_record(destination);

            ASSERT_TRUE(record.has_value());

            expect_equal(record->entry, entry);

            EXPECT_TRUE(check_integrity(*record));
        }
    }


    // ------------------------------------------------------------
    // Buffer boundaries
    // ------------------------------------------------------------

    TEST_F(RecordTest, EmptyBuffer)
    {
        EXPECT_FALSE(write_record({}, counter, next, entry));
        EXPECT_FALSE(read_record({}).has_value());
        EXPECT_FALSE(update_next({}, next));
    }


    TEST_F(RecordTest, ExactFit)
    {
        std::vector<std::byte> destination(record_size(entry));

        ASSERT_TRUE(write_record(
            destination,
            counter,
            next,
            entry
        ));

        const auto record = read_record(destination);

        ASSERT_TRUE(record.has_value());

        expect_equal(record->entry, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, HeaderOnlyExactFit)
    {
        std::array<std::byte, header_size> destination{};

        ASSERT_TRUE(write_record(destination, counter, next, {}));

        const auto record = read_record(destination);

        ASSERT_TRUE(record.has_value());

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, InsufficientDestinationAtEveryBoundary)
    {
        buffer.fill(std::byte{0xAA});

        const auto original = buffer;
        const auto size = record_size(entry);

        for (std::size_t i = 0; i < size; ++i) {
            SCOPED_TRACE(i);

            EXPECT_FALSE(write_record(
                MutableBlob{buffer}.first(i),
                counter,
                next,
                entry
            ));

            EXPECT_EQ(buffer, original);
        }
    }


    TEST_F(RecordTest, TruncatedSourceAtEveryBoundary)
    {
        ASSERT_TRUE(write());

        const auto size = record_size(entry);

        for (std::size_t i = 0; i < size; ++i) {
            SCOPED_TRACE(i);

            EXPECT_FALSE(
                read_record(Blob{buffer}.first(i)).has_value()
            );
        }
    }


    TEST_F(RecordTest, WriteDoesNotTouchSurroundingMemory)
    {
        buffer.fill(std::byte{0xAA});

        constexpr std::size_t prefix = 17;

        const auto size = record_size(entry);

        auto destination = MutableBlob{buffer}.subspan(prefix);

        ASSERT_TRUE(write_record(
            destination,
            counter,
            next,
            entry
        ));

        for (std::size_t i = 0; i < prefix; ++i)
            EXPECT_EQ(buffer[i], std::byte{0xAA});

        for (std::size_t i = prefix + size; i < buffer.size(); ++i)
            EXPECT_EQ(buffer[i], std::byte{0xAA});
    }


    TEST_F(RecordTest, OverlappingSourceAndDestination)
    {
        ASSERT_TRUE(write());

        const auto record = read();

        ASSERT_TRUE(record.has_value());

        const auto original = buffer;

        EXPECT_FALSE(write_record(
            buffer,
            counter + 1,
            next,
            record->entry
        ));

        EXPECT_EQ(buffer, original);
    }


    // ------------------------------------------------------------
    // Field size limits
    // ------------------------------------------------------------

    TEST_F(RecordTest, MaximumTagAndFormatSize)
    {
        constexpr auto maximum =
            std::numeric_limits<string_size_t>::max();

        const std::string text(maximum, 'A');

        entry = LogEntry{
            .tag = text,
            .format = text
        };

        std::vector<std::byte> destination(record_size(entry));

        ASSERT_TRUE(write_record(
            destination,
            counter,
            next,
            entry
        ));

        const auto record = read_record(destination);

        ASSERT_TRUE(record.has_value());

        expect_equal(record->entry, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, TagTooLong)
    {
        const std::string text(65536, 'A');

        entry.tag = text;

        std::vector<std::byte> destination(
            record_size(entry),
            std::byte{0xAA}
        );

        const auto original = destination;

        EXPECT_FALSE(write_record(
            destination,
            counter,
            next,
            entry
        ));

        EXPECT_EQ(destination, original);
    }


    TEST_F(RecordTest, FormatTooLong)
    {
        const std::string text(65536, 'A');

        entry.format = text;

        std::vector<std::byte> destination(
            record_size(entry),
            std::byte{0xAA}
        );

        const auto original = destination;

        EXPECT_FALSE(write_record(
            destination,
            counter,
            next,
            entry
        ));

        EXPECT_EQ(destination, original);
    }


    TEST_F(RecordTest, MessageLargerThan64KiB)
    {
        const std::string text(100000, 'A');

        entry.message = text;

        std::vector<std::byte> destination(record_size(entry));

        ASSERT_TRUE(write_record(
            destination,
            counter,
            next,
            entry
        ));

        const auto record = read_record(destination);

        ASSERT_TRUE(record.has_value());

        expect_equal(record->entry, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, LargeBlob)
    {
        const std::vector<std::byte> data(
            1024 * 1024,
            std::byte{0xAB}
        );

        entry.blob = data;

        std::vector<std::byte> destination(record_size(entry));

        ASSERT_TRUE(write_record(
            destination,
            counter,
            next,
            entry
        ));

        const auto record = read_record(destination);

        ASSERT_TRUE(record.has_value());

        expect_equal(record->entry, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    // ------------------------------------------------------------
    // CRC
    // ------------------------------------------------------------

    TEST(RecordCrcTest, ReferenceImplementation)
    {
        if constexpr (CHAR_BIT != 8)
            GTEST_SKIP();

        constexpr std::string_view text = "123456789";

        EXPECT_EQ(
            reference_crc32(std::as_bytes(std::span{text})),
            0xCBF43926u
        );
    }


    TEST_F(RecordTest, CrcMatchesReferenceImplementation)
    {
        ASSERT_TRUE(write());

        const auto record = read();

        ASSERT_TRUE(record.has_value());

        constexpr std::size_t offset = 224 / CHAR_BIT;

        const auto covered = Blob{buffer}
            .first(record_size(entry))
            .subspan(offset);

        EXPECT_EQ(
            record->header.crc,
            reference_crc32(covered)
        );
    }


    TEST_F(RecordTest, CrcDoesNotDependOnNext)
    {
        ASSERT_TRUE(write());

        const auto first = read();

        ASSERT_TRUE(first.has_value());

        const auto crc = first->header.crc;

        ASSERT_TRUE(write_record(
            buffer,
            counter,
            next + 1,
            entry,
            utc_time,
            sort_time
        ));

        const auto second = read();

        ASSERT_TRUE(second.has_value());

        EXPECT_EQ(second->header.crc, crc);
    }


    // ------------------------------------------------------------
    // Link updates
    // ------------------------------------------------------------

    TEST_F(RecordTest, UpdateNext)
    {
        ASSERT_TRUE(write());

        constexpr offset_t new_next = 0x123456789ABCDEF0ULL;

        ASSERT_TRUE(update_next(buffer, new_next));

        const auto record = read();

        ASSERT_TRUE(record.has_value());

        EXPECT_EQ(record->header.next, new_next);
        EXPECT_EQ(record->header.next_inv, ~new_next);

        expect_equal(record->entry, entry);

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, UpdateNextChangesOnlyLinks)
    {
        ASSERT_TRUE(write());

        const auto original = buffer;

        ASSERT_TRUE(update_next(buffer, 42));

        constexpr auto begin = 64 / CHAR_BIT;
        constexpr auto end = 192 / CHAR_BIT;

        for (std::size_t i = 0; i < buffer.size(); ++i) {
            SCOPED_TRACE(i);

            if (i < begin || i >= end)
                EXPECT_EQ(buffer[i], original[i]);
        }
    }


    TEST_F(RecordTest, UpdateNextToZero)
    {
        ASSERT_TRUE(write());

        ASSERT_TRUE(update_next(buffer, 0));

        const auto record = read();

        ASSERT_TRUE(record.has_value());

        EXPECT_EQ(record->header.next, 0u);
        EXPECT_EQ(record->header.next_inv, ~offset_t{0});

        EXPECT_TRUE(check_integrity(*record));
    }


    TEST_F(RecordTest, UpdateNextRepairsBrokenLink)
    {
        ASSERT_TRUE(write());

        buffer[Layout::offset<&Header::next>()] ^= std::byte{0x01};

        const auto damaged = read();

        ASSERT_TRUE(damaged.has_value());
        EXPECT_FALSE(check_integrity(*damaged));

        ASSERT_TRUE(update_next(buffer, next));

        const auto repaired = read();

        ASSERT_TRUE(repaired.has_value());
        EXPECT_TRUE(check_integrity(*repaired));
    }


    TEST_F(RecordTest, UpdateNextRejectsTruncatedRecord)
    {
        ASSERT_TRUE(write());

        const auto original = buffer;

        const auto size = record_size(entry);

        for (std::size_t i = 0; i < size; ++i) {
            SCOPED_TRACE(i);

            EXPECT_FALSE(update_next(
                MutableBlob{buffer}.first(i),
                42
            ));

            EXPECT_EQ(buffer, original);
        }
    }


    TEST_F(RecordTest, UpdateNextRejectsInvalidSignature)
    {
        ASSERT_TRUE(write());

        buffer[0] ^= std::byte{0x01};

        const auto original = buffer;

        EXPECT_FALSE(update_next(buffer, 42));

        EXPECT_EQ(buffer, original);
    }


    // ------------------------------------------------------------
    // Corruption
    // ------------------------------------------------------------

    TEST_F(RecordTest, ZeroFilledBuffer)
    {
        buffer.fill(std::byte{0});

        EXPECT_FALSE(read().has_value());
    }


    TEST_F(RecordTest, OnesFilledBuffer)
    {
        buffer.fill(std::byte{0xFF});

        EXPECT_FALSE(read().has_value());
    }


    TEST_F(RecordTest, InvalidSignature)
    {
        ASSERT_TRUE(write());

        buffer[0] ^= std::byte{0x01};

        EXPECT_FALSE(read().has_value());
    }


    TEST_F(RecordTest, CorruptedCrc)
    {
        ASSERT_TRUE(write());

        buffer[Layout::offset<&Header::crc>()] ^= std::byte{0x01};

        const auto record = read();

        ASSERT_TRUE(record.has_value());

        EXPECT_FALSE(check_integrity(*record));
    }


    TEST_F(RecordTest, CorruptedPayload)
    {
        ASSERT_TRUE(write());

        buffer[header_size] ^= std::byte{0x01};

        const auto record = read();

        ASSERT_TRUE(record.has_value());

        EXPECT_FALSE(check_integrity(*record));
    }


    TEST_F(RecordTest, CorruptedBlobSize)
    {
        ASSERT_TRUE(write());

        std::memset(
            buffer.data() + Layout::offset<&Header::blob_size>(),
            0xFF,
            sizeof(blob_size_t)
        );

        EXPECT_FALSE(read().has_value());
    }


    TEST_F(RecordTest, CorruptedMessageSize)
    {
        ASSERT_TRUE(write());

        std::memset(
            buffer.data() + Layout::offset<&Header::message_size>(),
            0xFF,
            sizeof(message_size_t)
        );

        EXPECT_FALSE(read().has_value());
    }


    TEST_F(RecordTest, CorruptedTagSize)
    {
        ASSERT_TRUE(write());

        std::memset(
            buffer.data() + Layout::offset<&Header::tag_size>(),
            0xFF,
            sizeof(string_size_t)
        );

        EXPECT_FALSE(read().has_value());
    }


    TEST_F(RecordTest, CorruptedFormatSize)
    {
        ASSERT_TRUE(write());

        std::memset(
            buffer.data() + Layout::offset<&Header::format_size>(),
            0xFF,
            sizeof(string_size_t)
        );

        EXPECT_FALSE(read().has_value());
    }


    TEST_F(RecordTest, EverySingleBitCorruption)
    {
        ASSERT_TRUE(write());

        const auto size = record_size(entry);

        auto source = MutableBlob{buffer}.first(size);

        for (std::size_t i = 0; i < size; ++i) {
            SCOPED_TRACE(i);

            for (int bit = 0; bit < CHAR_BIT; ++bit) {
                SCOPED_TRACE(bit);

                const auto mask = std::byte{1} << bit;

                source[i] ^= mask;

                const auto record = read_record(source);

                if (record.has_value())
                    EXPECT_FALSE(check_integrity(*record));

                source[i] ^= mask;
            }
        }

        const auto restored = read_record(source);

        ASSERT_TRUE(restored.has_value());

        EXPECT_TRUE(check_integrity(*restored));
    }


    TEST_F(RecordTest, InconsistentRecordView)
    {
        ASSERT_TRUE(write());

        auto record = read();

        ASSERT_TRUE(record.has_value());

        ++record->header.message_size;

        EXPECT_FALSE(check_integrity(*record));
    }


    // ------------------------------------------------------------
    // Randomized tests
    // ------------------------------------------------------------

    TEST_F(RecordTest, RandomizedRoundTrip)
    {
        std::mt19937_64 random{0x12345678};

        std::uniform_int_distribution<std::size_t> length(0, 128);
        std::uniform_int_distribution<unsigned int> byte(0, 255);

        const auto random_string = [&] {
            std::string result(length(random), '\0');

            for (auto& ch : result)
                ch = static_cast<char>(byte(random));

            return result;
        };

        for (std::size_t i = 0; i < 10000; ++i) {
            SCOPED_TRACE(i);

            const auto tag = random_string();
            const auto message = random_string();
            const auto format = random_string();

            std::vector<std::byte> data(length(random));

            for (auto& value : data)
                value = static_cast<std::byte>(byte(random));

            const LogEntry input{
                .tag = tag,
                .message = message,
                .format = format,
                .blob = data
            };

            const counter_t random_counter = random();
            const offset_t random_next = random();
            const timestamp_t random_utc = random();
            const timestamp_t random_sort = random();

            auto destination = MutableBlob{buffer}.first(
                record_size(input)
            );

            ASSERT_TRUE(write_record(
                destination,
                random_counter,
                random_next,
                input,
                random_utc,
                random_sort
            ));

            const auto record = read_record(destination);

            ASSERT_TRUE(record.has_value());

            EXPECT_EQ(record->header.counter, random_counter);
            EXPECT_EQ(record->header.next, random_next);
            EXPECT_EQ(record->header.utc_time, random_utc);
            EXPECT_EQ(record->header.sort_time, random_sort);

            expect_equal(record->entry, input);

            EXPECT_TRUE(check_integrity(*record));
        }
    }


    TEST_F(RecordTest, RandomGarbage)
    {
        std::mt19937_64 random{0x87654321};

        std::uniform_int_distribution<std::size_t> length(
            0,
            buffer.size()
        );

        std::uniform_int_distribution<unsigned int> byte(0, 255);

        for (std::size_t i = 0; i < 10000; ++i) {
            for (auto& value : buffer)
                value = static_cast<std::byte>(byte(random));

            auto source = MutableBlob{buffer}.first(length(random));

            const auto record = read_record(source);

            if (record.has_value()) {
                EXPECT_LE(record_size(record->entry), source.size());

                static_cast<void>(check_integrity(*record));
            }
        }
    }


    TEST_F(RecordTest, RandomGarbageWithValidSignature)
    {
        ASSERT_TRUE(write());

        constexpr auto signature_size = sizeof(Header::signature);

        std::mt19937_64 random{0xABCDEF};

        std::uniform_int_distribution<unsigned int> byte(0, 255);

        for (std::size_t i = 0; i < 10000; ++i) {
            for (auto& value : MutableBlob{buffer}.subspan(signature_size))
                value = static_cast<std::byte>(byte(random));

            const auto record = read();

            if (record.has_value()) {
                EXPECT_LE(record_size(record->entry), buffer.size());

                static_cast<void>(check_integrity(*record));
            }
        }
    }


} // namespace logweaver::impl
