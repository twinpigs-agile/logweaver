// File: src/storage/config.hpp
#pragma once

#include "../severity.hpp"

#include <filesystem>
#include <iosfwd>
#include <stdexcept>
#include <vector>


namespace logweaver::impl {

    class ConfigError : public std::invalid_argument {
    public:
        using std::invalid_argument::invalid_argument;
    };

    // Creation settings only. A published file contains its own configuration.
    struct StorageConfig {
        std::vector<std::uint64_t> sizes;
        SeverityMapping mapping{};

        [[nodiscard]] static StorageConfig parse(std::istream& input);

        // Only a missing file selects the built-in configuration.
        [[nodiscard]] static StorageConfig load(const std::filesystem::path& file);
    };

} // namespace logweaver::impl
