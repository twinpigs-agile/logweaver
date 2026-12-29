// File: src/storage/config.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "../ini.hpp"
#include "../severity.hpp"

#include <filesystem>
#include <iosfwd>
#include <vector>


namespace logweaver::impl {

    // Creation settings only. A published file contains its own configuration.
    struct StorageConfig {
        std::vector<std::uint64_t> sizes;
        SeverityMapping mapping{};

        [[nodiscard]] static StorageConfig parse(std::istream& input);

        // Only a missing file selects the built-in configuration.
        [[nodiscard]] static StorageConfig load(const std::filesystem::path& file);
    };

} // namespace logweaver::impl
