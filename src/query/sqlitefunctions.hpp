// File: src/query/sqlitefunctions.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "ir.hpp"

struct sqlite3;
struct sqlite3_stmt;


namespace logweaver::impl::query {

    // Connection setup and binding only. Neither function runs a query.
    [[nodiscard]] int register_sqlite_functions(sqlite3* db);
    [[nodiscard]] int bind_sqlite_value(sqlite3_stmt* statement, int position, const Value& value);

} // namespace logweaver::impl::query
