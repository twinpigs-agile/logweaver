// File: src/storage/config.cpp
#include "config.hpp"
#include "../ringbuffer/ringbuffers.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <fstream>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>


namespace logweaver::impl {

    namespace {

        constexpr std::array<std::string_view, severity_count> levels{
            "system", "fatal", "critical", "error", "warning", "info", "debug", "trace"
        };

        [[noreturn]] void invalid(std::size_t line, const char* message)
        {
            throw ConfigError("logweaver.conf:" + std::to_string(line) + ": " + message);
        }

        std::string_view trim(std::string_view text)
        {
            const auto first = text.find_first_not_of(" \t");
            if (first == text.npos)
                return {};
            return text.substr(first, text.find_last_not_of(" \t") - first + 1);
        }

        std::uint64_t number(std::string_view text, std::size_t line)
        {
            if (text.empty())
                invalid(line, "missing number");
            std::uint64_t value{};
            const auto end = text.data() + text.size();
            const auto result = std::from_chars(text.data(), end, value);
            if (result.ec != std::errc{} || result.ptr != end)
                invalid(line, "expected an unsigned decimal integer");
            return value;
        }

        std::uint64_t buffer_size(std::string_view text, std::size_t line)
        {
            std::uint64_t scale = 1;
            const auto suffix = std::string_view{"KMG"}.find(text.back());
            if (suffix != std::string_view::npos) {
                scale <<= 10 * (suffix + 1);
                text.remove_suffix(1);
            }
            const auto value = number(text, line);
            if (value > std::numeric_limits<std::uint64_t>::max() / scale)
                invalid(line, "buffer size overflow");
            if (value * scale < RingBuffer::minimum_size)
                invalid(line, "buffer cannot hold its headers and one record");
            return value * scale;
        }

    } // namespace

    StorageConfig StorageConfig::parse(std::istream& input)
    {
        enum class Section { none, buffers, routing };
        Section section = Section::none;
        bool buffers{}, routing{};
        // Never allocate by a user-supplied index. Accept entries in any order.
        std::map<std::uint64_t, std::uint64_t> sizes;
        std::array<bool, severity_count> routed{};
        StorageConfig config;
        std::size_t line{};
        std::string raw;
        while (std::getline(input, raw)) {
            ++line;
            std::string_view text{raw};
            if (line == 1 && text.starts_with("\xEF\xBB\xBF"))
                text.remove_prefix(3);
            if (text.ends_with('\r'))
                text.remove_suffix(1);
            if (text.find('\0') != text.npos || text.find('\r') != text.npos)
                invalid(line, "invalid character");
            text = trim(text.substr(0, text.find_first_of("#;")));
            if (text.empty())
                continue;
            if (text == "[buffers]" || text == "[routing]") {
                section = text == "[buffers]" ? Section::buffers : Section::routing;
                auto& seen = section == Section::buffers ? buffers : routing;
                if (seen)
                    invalid(line, "duplicate section");
                seen = true;
                continue;
            }
            if (text.front() == '[' || section == Section::none)
                invalid(line, "expected [buffers] or [routing]");

            const auto separator = text.find('=');
            if (separator == text.npos)
                invalid(line, "expected key = value");
            const auto key = trim(text.substr(0, separator));
            const auto value = trim(text.substr(separator + 1));
            if (key.empty() || value.empty())
                invalid(line, "empty key or value");
            if (section == Section::buffers) {
                if (!sizes.emplace(number(key, line), buffer_size(value, line)).second)
                    invalid(line, "duplicate buffer index");
            } else {
                const auto it = std::ranges::find(levels, key);
                if (it == levels.end())
                    invalid(line, "unknown severity");
                const auto index = static_cast<std::size_t>(it - levels.begin());
                if (routed[index])
                    invalid(line, "duplicate severity");
                config.mapping[index] = number(value, line);
                routed[index] = true;
            }
        }
        if (input.bad() || !input.eof())
            throw std::ios_base::failure("Cannot read logweaver.conf");

        if (sizes.empty())
            invalid(line, "missing buffer definitions");
        config.sizes.reserve(sizes.size());
        for (const auto& [index, size] : sizes) {
            if (index != config.sizes.size())
                invalid(line, "buffer indices must be contiguous starting at zero");
            config.sizes.push_back(size);
        }
        const auto total = RingBuffers::required_size(config.sizes);
        if (!total || *total > std::numeric_limits<std::int64_t>::max())
            invalid(line, "storage size overflow");
        if (std::ranges::find(routed, false) != routed.end())
            invalid(line, "all severities must be routed");
        if (!valid_mapping(config.mapping, config.sizes.size()))
            invalid(line, "route references an undefined buffer");
        return config;
    }

    StorageConfig StorageConfig::load(const std::filesystem::path& file)
    {
        namespace fs = std::filesystem;
        if (fs::symlink_status(file).type() == fs::file_type::not_found) {
            constexpr std::uint64_t mib = 1024 * 1024;
            return {{mib, 4 * mib, 8 * mib, 16 * mib, 32 * mib, 64 * mib},
                    {0, 1, 1, 2, 3, 4, 5, 5}};
        }
        if (!fs::is_regular_file(file))
            throw ConfigError("Expected a regular file for logweaver.conf");
        std::ifstream input(file, std::ios::binary);
        if (!input)
            throw fs::filesystem_error("Cannot open logweaver.conf", file,
                                       std::error_code(errno, std::generic_category()));
        return parse(input);
    }

} // namespace logweaver::impl
