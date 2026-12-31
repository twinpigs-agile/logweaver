// File: src/severity.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "../include/logweaver/logger.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>


namespace logweaver::impl {

    using ::logweaver::Severity;

    inline constexpr std::size_t severity_count = static_cast<std::size_t>(Severity::system) + 1;
    static_assert(sizeof(Severity) == 1 && severity_count == 8);
    static_assert(Severity::trace == Severity{0} && Severity::debug == Severity{1} &&
                  Severity::info == Severity{2} && Severity::warning == Severity{3} &&
                  Severity::error == Severity{4} && Severity::critical == Severity{5} &&
                  Severity::fatal == Severity{6} && Severity::system == Severity{7});

    constexpr std::optional<Severity> severity_named(std::string_view name) noexcept
    {
        constexpr std::array<std::string_view, severity_count> names{
            "trace", "debug", "info", "warning", "error", "critical", "fatal", "system"
        };
        for (std::size_t i = 0; i < names.size(); ++i)
            if (names[i] == name)
                return static_cast<Severity>(i);
        return {};
    }

    constexpr bool valid_severity(Severity value) noexcept
    {
        return static_cast<std::uint8_t>(value) < severity_count;
    }

    using SeverityMapping = std::array<std::uint64_t, severity_count>;

    constexpr bool valid_mapping(const SeverityMapping& mapping, std::uint64_t count) noexcept
    {
        for (auto index : mapping)
            if (index >= count)
                return false;
        return true;
    }

} // namespace logweaver::impl
