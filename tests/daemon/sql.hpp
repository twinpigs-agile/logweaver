// File: tests/daemon/sql.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <sqlite3.h>

#include <filesystem>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <string>


namespace logweaver::impl::daemon {

    // Independent connections inspect only committed data and can hold
    // real SQLite locks or add constraints to exercise error paths.
    class Sql {
    public:
        explicit Sql(const std::filesystem::path& path)
        {
            sqlite3* handle{};
            const auto name = path.u8string();
            const auto code = sqlite3_open_v2(reinterpret_cast<const char*>(name.c_str()), &handle,
                                              SQLITE_OPEN_READWRITE, nullptr);
            db_.reset(handle);
            if (code != SQLITE_OK)
                throw std::runtime_error("Could not open test database");
        }

        void exec(const char* sql)
        {
            if (sqlite3_exec(db_.get(), sql, nullptr, nullptr, nullptr) != SQLITE_OK)
                throw std::runtime_error(sqlite3_errmsg(db_.get()));
        }

        std::string scalar(const char* sql, std::initializer_list<sqlite3_int64> parameters = {})
        {
            sqlite3_stmt* raw{};
            if (sqlite3_prepare_v2(db_.get(), sql, -1, &raw, nullptr) != SQLITE_OK)
                throw std::runtime_error(sqlite3_errmsg(db_.get()));
            const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(raw, sqlite3_finalize);
            int index = 1;
            for (const auto value : parameters) {
                if (sqlite3_bind_int64(raw, index++, value) != SQLITE_OK)
                    throw std::runtime_error(sqlite3_errmsg(db_.get()));
            }
            if (sqlite3_step(raw) != SQLITE_ROW || sqlite3_column_type(raw, 0) == SQLITE_NULL)
                throw std::runtime_error("Expected a non-null result");
            const auto* value = reinterpret_cast<const char*>(sqlite3_column_text(raw, 0));
            return std::string(value, static_cast<std::size_t>(sqlite3_column_bytes(raw, 0)));
        }

        std::string plan(const char* sql)
        {
            const auto explain = std::string("EXPLAIN QUERY PLAN ") + sql;
            sqlite3_stmt* raw{};
            if (sqlite3_prepare_v2(db_.get(), explain.c_str(), -1, &raw, nullptr) != SQLITE_OK)
                throw std::runtime_error(sqlite3_errmsg(db_.get()));
            const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(raw, sqlite3_finalize);
            std::string result;
            int code;
            while ((code = sqlite3_step(raw)) == SQLITE_ROW) {
                const auto* detail = sqlite3_column_text(raw, 3);
                if (!detail)
                    throw std::runtime_error("Missing SQLite query plan detail");
                result += reinterpret_cast<const char*>(detail);
                result += '\n';
            }
            if (code != SQLITE_DONE)
                throw std::runtime_error(sqlite3_errmsg(db_.get()));
            return result;
        }

        std::string counters()
        {
            return scalar("SELECT coalesce(group_concat(counter), '') FROM (SELECT counter FROM events ORDER BY counter)");
        }

        sqlite3_int64 integer(const char* sql)
        {
            sqlite3_stmt* raw{};
            if (sqlite3_prepare_v2(db_.get(), sql, -1, &raw, nullptr) != SQLITE_OK)
                throw std::runtime_error(sqlite3_errmsg(db_.get()));
            const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt(raw, sqlite3_finalize);
            if (sqlite3_step(raw) != SQLITE_ROW || sqlite3_column_type(raw, 0) != SQLITE_INTEGER)
                throw std::runtime_error("Expected an SQLite integer");
            return sqlite3_column_int64(raw, 0);
        }

    private:
        std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> db_{nullptr, sqlite3_close_v2};
    };

} // namespace logweaver::impl::daemon
