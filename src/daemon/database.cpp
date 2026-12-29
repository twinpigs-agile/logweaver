// File: src/daemon/database.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "database.hpp"
#include "daemonconfig.hpp"
#include "sqlitedatabase.hpp"
#include "../ini.hpp"


namespace logweaver::impl::daemon {

    std::unique_ptr<Database> open_database(const DaemonConfig& config)
    {
        if (config.driver == "sqlite")
            return std::make_unique<SQLiteDatabase>(config.directory, config.sqlite);
        throw ConfigError("Unsupported database driver " + config.driver);
    }

} // namespace logweaver::impl::daemon
