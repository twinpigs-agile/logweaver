// File: src/severity.hpp
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>


namespace logweaver::impl {

    // Persistent values and indices in the storage configuration.
    enum class Severity : std::uint8_t {
        system = 0, // Reserved for LogWeaver diagnostics.
        fatal = 1,
        critical = 2,
        error = 3,
        warning = 4,
        info = 5,
        debug = 6,
        trace = 7
    };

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
