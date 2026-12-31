// File: src/daemon/sqliteschema.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "database.hpp"

struct sqlite3;

namespace logweaver::impl::daemon::sqlite {

    struct SQLiteError : DatabaseError {
        int code;
        SQLiteError(int code, const std::string& message) : DatabaseError(message), code(code) {}
    };

    inline constexpr auto read_watermark = "SELECT last_ingestion_id FROM database_state WHERE id=1";

    // With create=false an uninitialized file returns false. Only the
    // collector may retry with create=true under writer ownership.
    bool check_schema(sqlite3* db, bool create);

} // namespace logweaver::impl::daemon::sqlite
