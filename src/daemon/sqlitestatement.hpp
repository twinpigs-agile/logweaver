// File: src/daemon/sqlitestatement.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "sqliteschema.hpp"

#include <sqlite3.h>

#include <array>
#include <limits>
#include <string_view>


namespace logweaver::impl::daemon::sqlite {

    using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

    inline void check(sqlite3* db, int code)
    {
        if (code != SQLITE_OK)
            throw SQLiteError(code, std::string("SQLite: ") + (db ? sqlite3_errmsg(db) : sqlite3_errstr(code)));
    }

    inline void execute(sqlite3* db, const char* sql)
    {
        check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr));
    }

    inline Statement prepare(sqlite3* db, const char* sql)
    {
        sqlite3_stmt* statement{};
        check(db, sqlite3_prepare_v3(db, sql, -1, SQLITE_PREPARE_PERSISTENT, &statement, nullptr));
        return Statement(statement, sqlite3_finalize);
    }


    // Limit all borrowed bindings to a single execution, including on error.
    class Execution {
    public:
        explicit Execution(const Statement& statement) noexcept
            : stmt_(statement.get()), db_(sqlite3_db_handle(stmt_))
        {}

        ~Execution()
        {
            sqlite3_reset(stmt_);
            sqlite3_clear_bindings(stmt_);
        }

        void uuid(Uuid id) const
        {
            std::array<unsigned char, 16> bytes{};
            for (unsigned i = 0; i < 8; ++i) {
                bytes[7 - i] = static_cast<unsigned char>(id.high >> (8 * i));
                bytes[15 - i] = static_cast<unsigned char>(id.low >> (8 * i));
            }
            check(db_, sqlite3_bind_blob(stmt_, 1, bytes.data(), 16, SQLITE_TRANSIENT));
        }

        void null(int index) const
        {
            check(db_, sqlite3_bind_null(stmt_, index));
        }

        void number(int index, sqlite3_int64 value) const
        {
            check(db_, sqlite3_bind_int64(stmt_, index, value));
        }

        void text(int index, std::string_view value) const
        {
            check(db_, sqlite3_bind_text64(stmt_, index, value.empty() ? "" : value.data(),
                                          value.size(), SQLITE_STATIC, SQLITE_UTF8));
        }

        void blob(int index, Blob value) const
        {
            check(db_, value.empty() ? sqlite3_bind_zeroblob(stmt_, index, 0)
                                     : sqlite3_bind_blob64(stmt_, index, value.data(), value.size(), SQLITE_STATIC));
        }

        void run() const
        {
            const auto code = sqlite3_step(stmt_);
            if (code != SQLITE_DONE)
                check(db_, code);
        }

        bool next() const
        {
            const auto code = sqlite3_step(stmt_);
            if (code == SQLITE_DONE)
                return false;
            if (code != SQLITE_ROW)
                check(db_, code);
            return true;
        }

        sqlite3_int64 integer(int column) const
        {
            if (sqlite3_column_type(stmt_, column) != SQLITE_INTEGER)
                throw ConsistencyError("Invalid SQLite integer");
            return sqlite3_column_int64(stmt_, column);
        }

        counter_t counter(int column = 0) const
        {
            const auto value = integer(column);
            if (value <= 0)
                throw ConsistencyError("Invalid SQLite counter");
            return static_cast<counter_t>(value);
        }

        bool is_null(int column) const
        {
            return sqlite3_column_type(stmt_, column) == SQLITE_NULL;
        }

        std::string_view string(int column) const
        {
            const auto* value = sqlite3_column_text(stmt_, column);
            if (!value)
                throw DatabaseError("Missing SQLite schema field");
            const auto size = static_cast<std::size_t>(sqlite3_column_bytes(stmt_, column));
            return {reinterpret_cast<const char*>(value), size};
        }

        std::uint32_t crc(int column = 0) const
        {
            const auto value = sqlite3_column_int64(stmt_, column);
            if (sqlite3_column_type(stmt_, column) != SQLITE_INTEGER || value < 0 ||
                value > std::numeric_limits<std::uint32_t>::max())
                throw ConsistencyError("Invalid SQLite record_crc");
            return static_cast<std::uint32_t>(value);
        }

    private:
        sqlite3_stmt* stmt_;
        sqlite3* db_;
    };

    inline Uuid decode_uuid(const unsigned char* bytes)
    {
        Uuid id;
        for (int i = 0; i < 8; ++i) {
            id.high = (id.high << 8) | bytes[i];
            id.low = (id.low << 8) | bytes[i + 8];
        }
        return id;
    }

    inline DatabaseState read_state(const Statement& statement)
    {
        Execution row(statement);
        auto* stmt = statement.get();
        if (!row.next())
            throw DatabaseError("Missing or inconsistent SQLite database state");
        if (sqlite3_column_type(stmt, 0) != SQLITE_BLOB || sqlite3_column_bytes(stmt, 0) != 16)
            throw DatabaseError("Missing or invalid SQLite database UUID");
        const auto* bytes = static_cast<const unsigned char*>(sqlite3_column_blob(stmt, 0));
        // Both platform providers generate version 4 with the RFC variant.
        if (!bytes || (bytes[6] & 0xf0) != 0x40 || (bytes[8] & 0xc0) != 0x80)
            throw DatabaseError("Invalid SQLite database UUID");
        const auto watermark = row.integer(1);
        if (watermark < 0)
            throw DatabaseError("Invalid SQLite ingestion watermark");
        return {decode_uuid(bytes), watermark};
    }

    class Transaction {
    public:
        Transaction(sqlite3* db, const char* begin) : db_(db) { execute(db_, begin); }
        Transaction(const Transaction&) = delete;
        Transaction& operator=(const Transaction&) = delete;

        ~Transaction()
        {
            if (!sqlite3_get_autocommit(db_))
                sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
        }

        void commit() { execute(db_, "COMMIT"); }

    private:
        sqlite3* db_;
    };

} // namespace logweaver::impl::daemon::sqlite
