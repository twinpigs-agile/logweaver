// File: tests/storage/test_config.cpp
// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include "../../src/storage/config.hpp"
#include "../../src/platform/storageextent.hpp"
#include "../../src/ringbuffer/storageformat.hpp"
#include "../../src/ringbuffer/ringbuffer.hpp"

#include "../ringbuffer/storage_fixture.hpp"

#include <sstream>
#include <stdexcept>
#include <string>


namespace logweaver::impl {

    namespace {

        const std::string routes =
            "[routing]\nsystem=0\nfatal=0\ncritical=0\nerror=0\nwarning=0\ninfo=0\ndebug=0\ntrace=0\n";
        const std::string buffers = "[buffers]\n0=1K\n";

        StorageConfig parse(const std::string& text)
        {
            std::istringstream input(text);
            return StorageConfig::parse(input);
        }

    } // namespace

    TEST(StorageConfigTest, ExampleConfiguration)
    {
        const auto root = std::filesystem::path{__FILE__}.parent_path().parent_path().parent_path();
        const auto config = StorageConfig::load(root / "examples" / "logweaver.conf");
        EXPECT_EQ(config.sizes, (std::vector<std::uint64_t>{1 << 20, 4 << 20, 8 << 20,
                                                           16 << 20, 32 << 20, 64 << 20}));
        EXPECT_EQ(config.mapping, (SeverityMapping{5, 5, 4, 3, 2, 1, 1, 0}));
    }

    TEST(StorageConfigTest, DistinctNamedRoutesRoundTripAllLevels)
    {
        const auto config = parse(
            "[buffers]\n0=1K\n1=1K\n2=1K\n3=1K\n4=1K\n5=1K\n6=1K\n7=1K\n"
            "[routing]\nerror=0\nsystem=4\ninfo=7\ndebug=6\nfatal=5\ntrace=3\ncritical=1\nwarning=2\n");
        std::vector<std::byte> memory(*RingBuffers::required_size(config.sizes));
        RingBuffers rings(memory);
        ASSERT_EQ(rings.initialize(config.sizes, fixture::metadata, config.mapping), RingError::none);
        constexpr std::array by_ring{Severity::error, Severity::critical, Severity::warning, Severity::trace,
                                     Severity::system, Severity::fatal, Severity::debug, Severity::info};
        for (const auto level : by_ring) {
            if (level == Severity::system)
                ASSERT_TRUE(rings.write_system({}));
            else
                ASSERT_TRUE(rings.write({.severity = level}));
        }
        ASSERT_EQ(rings.validate(), RingError::none);
        for (std::size_t i = 0; i < by_ring.size(); ++i) {
            const auto item = rings.buffer(i)->first();
            ASSERT_TRUE(item);
            EXPECT_EQ(item->record.severity(), by_ring[i]);
            EXPECT_TRUE(check_integrity(item->record));
        }
    }

    TEST(StorageConfigTest, BinaryUnitsCommentsWhitespaceAndArbitraryOrder)
    {
        const auto config = parse(
            "\xEF\xBB\xBF  # UTF-8\r\n\t[routing] ; levels\r\n\r\n"
            "trace = 1\r\ninfo=2\ndebug=0\nsystem=3\nfatal=1\nerror=2\ncritical=3\nwarning=0\n"
            "[buffers]\n 2 = 3M  # middle\n0\t=\t1025\n3 = 1G\n1=17K");
        EXPECT_EQ(config.sizes, (std::vector<std::uint64_t>{1025, 17 * 1024, 3 << 20, 1ULL << 30}));
        EXPECT_EQ(config.mapping, (SeverityMapping{1, 0, 2, 0, 2, 3, 1, 3}));
    }

    TEST(StorageConfigTest, NativeLimitIncludesBothCollectionEdges)
    {
        constexpr auto largest = maximum_storage_size - 2 * storage::data_offset(1);
        const auto settings = [](std::uint64_t size) {
            return "[buffers]\n0=" + std::to_string(size) + "\n" + routes;
        };
        EXPECT_EQ(parse(settings(largest)).sizes, (std::vector<std::uint64_t>{largest}));
        EXPECT_THROW(parse(settings(largest + 1)), std::invalid_argument);
        const auto two_gib = "[buffers]\n0=2G\n" + routes;
        if (largest < (2ULL << 30)) {
            EXPECT_THROW(parse(two_gib), std::invalid_argument);
        } else {
            EXPECT_EQ(parse(two_gib).sizes, (std::vector<std::uint64_t>{2ULL << 30}));
        }
    }

    TEST(StorageConfigTest, ExactMinimumAndSharedRoutes)
    {
        const auto config = parse("[buffers]\n0=" + std::to_string(RingBuffer::minimum_size) + "\n" + routes);
        EXPECT_EQ(config.sizes, (std::vector<std::uint64_t>{RingBuffer::minimum_size}));
        EXPECT_EQ(config.mapping, SeverityMapping{});
    }

    TEST(StorageConfigTest, RejectMalformedOrRepeatedSectionsAndEntries)
    {
        const auto valid = buffers + routes;
        for (const auto* line : {"[other]", "[buffers]", "[routing]", "[buffers] extra", "info",
                                 "fatal=0", "SYSTEM=0", "unknown=0", "=1", "x=", "trace==0"}) {
            SCOPED_TRACE(line);
            EXPECT_THROW(parse(valid + line), std::invalid_argument);
        }
        EXPECT_THROW(parse(""), std::invalid_argument);
        EXPECT_THROW(parse("; no entries\n"), std::invalid_argument);
        EXPECT_THROW(parse("0=1K\n" + valid), std::invalid_argument);
        EXPECT_THROW(parse(routes), std::invalid_argument);
        EXPECT_THROW(parse(buffers), std::invalid_argument);
        EXPECT_THROW(parse(valid + std::string(1, '\0')), std::invalid_argument);
        EXPECT_THROW(parse(buffers + "0=2K\n" + routes), std::invalid_argument);
        EXPECT_THROW(parse(buffers + "00=2K\n" + routes), std::invalid_argument);
    }

    TEST(StorageConfigTest, RejectInvalidSizesIndicesAndOverflow)
    {
        for (const auto* size : {"", "0", "0K", "1", "K", "-1M", "+1K", "1.5M", "0x1000",
                                 "2k", "4KB", "2 M", "1T", "1Kx", "1K=2", "18446744073709551616",
                                 "18014398509481984K", "17592186044416M", "17179869184G",
                                 "9223372036854775807", "18446744073709551615"}) {
            SCOPED_TRACE(size);
            EXPECT_THROW(parse(std::string{"[buffers]\n0="} + size + "\n" + routes), std::invalid_argument);
        }
        EXPECT_THROW(parse("[buffers]\n0=" + std::to_string(RingBuffer::minimum_size - 1) + "\n" + routes),
                     std::invalid_argument);
        EXPECT_THROW(parse("[buffers]\n0=8589934592G\n1=8589934592G\n" + routes), std::invalid_argument);
        for (const auto* index : {"", "1", "-1", "+0", "2K", "abc", "18446744073709551615"}) {
            SCOPED_TRACE(index);
            EXPECT_THROW(parse(std::string{"[buffers]\n"} + index + "=1K\n" + routes), std::invalid_argument);
        }
        EXPECT_THROW(parse(buffers + "2=1M\n" + routes), std::invalid_argument);
    }

    TEST(StorageConfigTest, RejectMissingDuplicateAndInvalidRoutes)
    {
        for (const auto* key : {"system", "fatal", "critical", "error", "warning", "info", "debug", "trace"}) {
            SCOPED_TRACE(key);
            auto partial = routes;
            const auto start = partial.find(key);
            ASSERT_NE(start, partial.npos);
            partial.erase(start, partial.find('\n', start) - start + 1);
            EXPECT_THROW(parse(buffers + partial), std::invalid_argument);
            EXPECT_THROW(parse(buffers + routes + key + "=0"), std::invalid_argument);
            for (const auto* value : {"", "1", "-1", "0K", "1.0", "0=0", "18446744073709551616"})
                EXPECT_THROW(parse(buffers + partial + key + "=" + value), std::invalid_argument);
        }
    }

    TEST(StorageConfigTest, ReportSyntaxLocationAndReadFailure)
    {
        try {
            parse("[buffers]\n0=1K\n1=2MB\n" + routes);
            FAIL() << "Invalid size accepted";
        } catch (const std::invalid_argument& error) {
            EXPECT_NE(std::string_view{error.what()}.find("logweaver.conf:3:"), std::string_view::npos);
        }
        std::istringstream input(buffers + routes);
        input.setstate(std::ios::badbit);
        EXPECT_THROW(static_cast<void>(StorageConfig::parse(input)), std::ios_base::failure);
    }

} // namespace logweaver::impl
