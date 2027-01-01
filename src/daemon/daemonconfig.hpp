// File: src/daemon/daemonconfig.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "sqlitedatabase.hpp"
#include "../platform/paths.hpp"

#include <chrono>
#include <string>


namespace logweaver::impl::daemon {

    struct DaemonConfig {
        std::string driver{"sqlite"};
        std::filesystem::path directory{"database"};
        SQLiteSettings sqlite;
        bool rpc_enabled{};
        std::chrono::milliseconds maintenance_budget{50};
        std::chrono::milliseconds interval{1000};

        [[nodiscard]] static DaemonConfig load(const platform::Paths& paths);
    };

} // namespace logweaver::impl::daemon
