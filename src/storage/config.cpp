// File: src/storage/config.cpp
// SPDX-License-Identifier: Apache-2.0
#include "config.hpp"
#include "../ringbuffer/ringbuffers.hpp"

#include <algorithm>
#include <array>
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

        std::uint64_t buffer_size(std::string_view text, const IniReader& ini)
        {
            std::uint64_t scale = 1;
            const auto suffix = std::string_view{"KMG"}.find(text.back());
            if (suffix != std::string_view::npos) {
                scale <<= 10 * (suffix + 1);
                text.remove_suffix(1);
            }
            const auto value = ini.number(text);
            if (value > std::numeric_limits<std::uint64_t>::max() / scale)
                ini.invalid("buffer size overflow");
            if (value * scale < RingBuffer::minimum_size)
                ini.invalid("buffer cannot hold its headers and one record");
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
        IniReader ini(input, "logweaver.conf");
        std::string_view text;
        while (ini.next(text)) {
            if (text == "[buffers]" || text == "[routing]") {
                section = text == "[buffers]" ? Section::buffers : Section::routing;
                auto& seen = section == Section::buffers ? buffers : routing;
                if (seen)
                    ini.invalid("duplicate section");
                seen = true;
                continue;
            }
            if (text.front() == '[' || section == Section::none)
                ini.invalid("expected [buffers] or [routing]");

            const auto [key, value] = ini.entry(text);
            if (section == Section::buffers) {
                if (!sizes.emplace(ini.number(key), buffer_size(value, ini)).second)
                    ini.invalid("duplicate buffer index");
            } else {
                const auto it = std::ranges::find(levels, key);
                if (it == levels.end())
                    ini.invalid("unknown severity");
                const auto index = static_cast<std::size_t>(it - levels.begin());
                if (routed[index])
                    ini.invalid("duplicate severity");
                config.mapping[index] = ini.number(value);
                routed[index] = true;
            }
        }
        if (sizes.empty())
            ini.invalid("missing buffer definitions");
        config.sizes.reserve(sizes.size());
        for (const auto& [index, size] : sizes) {
            if (index != config.sizes.size())
                ini.invalid("buffer indices must be contiguous starting at zero");
            config.sizes.push_back(size);
        }
        const auto total = RingBuffers::required_size(config.sizes);
        if (!total || *total > std::numeric_limits<std::int64_t>::max())
            ini.invalid("storage size overflow");
        if (std::ranges::find(routed, false) != routed.end())
            ini.invalid("all severities must be routed");
        if (!valid_mapping(config.mapping, config.sizes.size()))
            ini.invalid("route references an undefined buffer");
        return config;
    }

    StorageConfig StorageConfig::load(const std::filesystem::path& file)
    {
        auto input = open_config(file);
        if (!input.is_open()) {
            constexpr std::uint64_t mib = 1024 * 1024;
            return {{mib, 4 * mib, 8 * mib, 16 * mib, 32 * mib, 64 * mib},
                    {0, 1, 1, 2, 3, 4, 5, 5}};
        }
        return parse(input);
    }

} // namespace logweaver::impl
