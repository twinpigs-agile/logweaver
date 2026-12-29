// File: src/daemon/daemonconfig.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "daemonconfig.hpp"
#include "../ini.hpp"

#include <limits>
#include <set>


namespace logweaver::impl::daemon {

    DaemonConfig DaemonConfig::load(const platform::Paths& paths)
    {
        DaemonConfig config;
        config.directory = paths.data_dir / config.directory;
        auto input = open_config(paths.config_dir / "logweaverd.conf");
        if (!input.is_open())
            return config;

        IniReader ini(input, "logweaverd.conf");
        enum class Section { none, database, collector };
        Section section = Section::none;
        std::set<std::string> seen;
        std::string_view text;
        while (ini.next(text)) {
            if (text.front() == '[') {
                if (text == "[database]")
                    section = Section::database;
                else if (text == "[collector]")
                    section = Section::collector;
                else
                    ini.invalid("unknown section " + std::string(text));
                if (!seen.emplace(text).second)
                    ini.invalid("duplicate section " + std::string(text));
                continue;
            }
            if (section == Section::none)
                ini.invalid("expected [database] or [collector]");
            const auto [key, value] = ini.entry(text);
            if (!seen.emplace(key).second)
                ini.invalid("duplicate setting " + std::string(key));

            if (section == Section::collector) {
                if (key != "interval_ms")
                    ini.invalid("unknown collector setting " + std::string(key));
                const auto ms = ini.number(value);
                if (!ms || ms > std::numeric_limits<int>::max())
                    ini.invalid("interval_ms must be in the range 1..2147483647");
                config.interval = std::chrono::milliseconds(ms);
            } else if (key == "driver") {
                if (value != "sqlite")
                    ini.invalid("unsupported database driver " + std::string(value));
                config.driver = value;
            } else if (key == "directory") {
                const std::filesystem::path path{std::u8string(value.begin(), value.end())};
                if (path.has_root_path() && !path.is_absolute())
                    ini.invalid("directory must be absolute or relative to the data directory");
                config.directory = paths.data_dir / path;
            } else if (key == "max_open_databases") {
                const auto count = ini.number(value);
                if (!count || count > std::numeric_limits<std::size_t>::max())
                    ini.invalid("max_open_databases must be a positive size");
                config.sqlite.max_open_databases = static_cast<std::size_t>(count);
            } else if (key == "max_idle_events") {
                config.sqlite.max_idle_events = ini.number(value);
            } else {
                ini.invalid("unknown database setting " + std::string(key));
            }
        }
        return config;
    }

} // namespace logweaver::impl::daemon
