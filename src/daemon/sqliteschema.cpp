// File: src/daemon/sqliteschema.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "sqlitestatement.hpp"
#include "sqlitedefinition.hpp"

#include "../platform/clock.hpp"

#include <initializer_list>
#include <span>


namespace logweaver::impl::daemon::sqlite {

    namespace {

        constexpr auto create_checkpoints = R"(CREATE TABLE checkpoints (
            storage_id BLOB NOT NULL,
            ring INTEGER NOT NULL,
            counter INTEGER NOT NULL,
            record_crc INTEGER NOT NULL,
            PRIMARY KEY (storage_id, ring)
        ) STRICT, WITHOUT ROWID)";

        constexpr auto create_events = R"(CREATE TABLE events (
            storage_id BLOB NOT NULL,
            counter INTEGER NOT NULL,
            record_crc INTEGER NOT NULL,
            ring INTEGER NOT NULL,
            received_ns INTEGER NOT NULL,
            time_base INTEGER NOT NULL,
            monotonic_ns INTEGER NOT NULL,
            utc_ns INTEGER NOT NULL,
            hostname TEXT NOT NULL,
            process TEXT NOT NULL,
            pid INTEGER NOT NULL,
            tid INTEGER NOT NULL,
            severity INTEGER NOT NULL CHECK (severity BETWEEN 0 AND 7),
            tag TEXT NOT NULL,
            message TEXT NOT NULL,
            format TEXT NOT NULL,
            blob BLOB NOT NULL,
            utc_offset_minutes INTEGER CHECK (utc_offset_minutes BETWEEN -1439 AND 1439),
            ingestion_id INTEGER PRIMARY KEY NOT NULL CHECK (ingestion_id >= 1)
        ) STRICT)";

        constexpr auto create_state = R"(CREATE TABLE database_state (
            id INTEGER PRIMARY KEY CHECK (id = 1),
            last_ingestion_id INTEGER NOT NULL CHECK (last_ingestion_id >= 0),
            database_id BLOB NOT NULL CHECK (length(database_id) = 16)
        ) STRICT)";

        sqlite3_int64 scalar(sqlite3* db, const char* sql)
        {
            const auto statement = prepare(db, sql);
            Execution query(statement);
            if (!query.next())
                throw DatabaseError("Missing SQLite schema information");
            return query.integer(0);
        }

        struct Column {
            std::string_view name;
            std::string_view type;
            int key_position{};
            bool not_null{true};
        };

        constexpr Column checkpoints[] = {
            {"storage_id", "BLOB", 1}, {"ring", "INTEGER", 2}, {"counter", "INTEGER"}, {"record_crc", "INTEGER"}
        };
        // The INTEGER PRIMARY KEY aliases rowid. SQLite reports pk=1 but
        // notnull=0 for this declaration without an explicit NOT NULL.
        constexpr Column state[] = {{"id", "INTEGER", 1, false}, {"last_ingestion_id", "INTEGER"},
                                    {"database_id", "BLOB"}};

        enum class Layout { without_rowid, rowid };

        void validate_table(sqlite3* db, std::string_view name, std::span<const Column> columns,
                            Layout layout = Layout::without_rowid)
        {
            const auto statement = prepare(db, R"(
                SELECT c.name, c.type, c.pk, c.[notnull], c.hidden, c.dflt_value
                FROM pragma_table_xinfo(?1,'main') c JOIN pragma_table_list t ON t.name=?1
                WHERE t.schema='main' AND t.type='table' AND t.wr=?2 AND t.strict ORDER BY c.cid
            )");
            Execution query(statement);
            query.text(1, name);
            query.number(2, layout == Layout::without_rowid);
            for (const auto& column : columns) {
                if (!query.next() || query.string(0) != column.name || query.string(1) != column.type ||
                    query.integer(2) != column.key_position || query.integer(3) != int(column.not_null) || query.integer(4) ||
                    !query.is_null(5))
                    throw DatabaseError("Unsupported SQLite column " + std::string(name) + "." + std::string(column.name));
            }
            if (query.next())
                throw DatabaseError("Unexpected SQLite columns in " + std::string(name));
        }

        void validate_index(sqlite3* db, std::string_view index,
                            std::initializer_list<std::string_view> columns, bool unique = false)
        {
            const auto statement = prepare(db, R"(
                SELECT c.cid, c.name, c.coll = 'BINARY' COLLATE NOCASE
                FROM pragma_index_list('events') i JOIN pragma_index_xinfo(i.name) c
                WHERE i.name=?1 AND i.[unique]=?2 AND NOT i.partial AND c.[key] ORDER BY c.seqno
            )");
            Execution query(statement);
            query.text(1, index);
            query.number(2, unique);
            // Ignore auxiliary rowids and direction, but require every ordinary
            // key in order with the effective BINARY collation.
            for (const auto column : columns) {
                if (!query.next() || query.integer(0) < 0 || query.string(1) != column || !query.integer(2))
                    throw DatabaseError("Missing or invalid SQLite index " + std::string(index));
            }
            if (query.next())
                throw DatabaseError("Missing or invalid SQLite index " + std::string(index));
        }

        // Column metadata omits CHECK expressions. Compare tokens against
        // the same definitions used to create these tables.
        void validate_definition(sqlite3* db, std::string_view name, std::string_view expected)
        {
            const auto statement = prepare(db, "SELECT sql FROM main.sqlite_schema "
                                               "WHERE type='table' AND name=?1 AND tbl_name=?1");
            Execution query(statement);
            query.text(1, name);
            if (!query.next() || !ddl::same_definition(query.string(0), expected))
                throw DatabaseError("Missing or invalid SQLite definition for " + std::string(name));
        }

        Uuid validate_ingestion_schema(sqlite3* db)
        {
            validate_table(db, "checkpoints", checkpoints);
            validate_definition(db, "events", create_events);
            validate_index(db, "events_identity", {"storage_id", "counter"}, true);
            validate_index(db, "events_utc_ns", {"utc_ns"});
            validate_index(db, "events_cover", {"ingestion_id", "utc_ns", "severity"});
            validate_table(db, "database_state", state, Layout::rowid);
            validate_definition(db, "database_state", create_state);
            // Capture the immutable identity in the same read that checks
            // the singleton and the range of surviving event identifiers.
            const auto validated = prepare(db, R"(
                SELECT database_id, last_ingestion_id FROM database_state
                WHERE id=1 AND (SELECT count(*) FROM database_state)=1
                  AND NOT EXISTS(SELECT 1 FROM events WHERE ingestion_id>last_ingestion_id)
                  AND NOT EXISTS(SELECT 1 FROM events WHERE ingestion_id<1)
            )");
            return read_state(validated).database_id;
        }

    } // namespace

    bool check_schema(sqlite3* db, bool create, Uuid* database_id)
    {
        // Recheck under writer ownership if the first read found an empty file.
        Transaction transaction(db, create ? "BEGIN IMMEDIATE" : "BEGIN");
        const auto version = scalar(db, "PRAGMA user_version");
        if (version == 0 && !scalar(db, "SELECT EXISTS(SELECT 1 FROM sqlite_schema)")) {
            if (!create) {
                transaction.commit();
                return false;
            }
            execute(db, create_checkpoints);
            execute(db, create_events);
            execute(db, "CREATE INDEX events_utc_ns ON events(utc_ns)");
            execute(db, "CREATE UNIQUE INDEX events_identity ON events(storage_id, counter)");
            execute(db, "CREATE INDEX events_cover ON events(ingestion_id, utc_ns, severity)");
            execute(db, create_state);
            const auto insert = prepare(db, "INSERT INTO database_state(id,last_ingestion_id,database_id) VALUES(1,0,?)");
            Execution row(insert);
            Uuid id;
            try {
                id = platform::new_uuid();
            } catch (const std::runtime_error& error) {
                throw DatabaseError(error.what());
            }
            row.uuid(id);
            row.run();
            execute(db, "PRAGMA user_version=5");
        } else if (version != 5) {
            throw DatabaseError("Unsupported SQLite schema version " + std::to_string(version));
        }
        const auto id = validate_ingestion_schema(db);
        transaction.commit();
        if (database_id)
            *database_id = id;
        return true;
    }

} // namespace logweaver::impl::daemon::sqlite
