// File: src/severity.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "../include/logweaver/logger.hpp"

#include <array>
#include <cstddef>
#include <cstdint>


namespace logweaver::impl {

    using ::logweaver::Severity;

    inline constexpr std::size_t severity_count = 8;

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
