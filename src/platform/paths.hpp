// File: src/platform/paths.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <filesystem>


namespace logweaver::impl::platform {

    struct Paths {
        std::filesystem::path config_dir;
        std::filesystem::path data_dir;
    };

    // The main program, even when called from a shared library.
    [[nodiscard]] std::filesystem::path executable_path();

    // Machine-wide locations, independent of the process environment overrides.
    [[nodiscard]] Paths system_paths();

    // A nonempty LOGWEAVER_HOME wins over LOGWEAVER_PORTABLE=1.
    // Override directories are created here. Failures propagate to the caller.
    [[nodiscard]] Paths resolve_paths();

} // namespace logweaver::impl::platform
