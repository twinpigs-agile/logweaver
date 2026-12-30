// File: src/daemon/sqlitedatabase.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "sqlitedatabase.hpp"
#include "sqlitedefinition.hpp"
#include "sqliteretention.hpp"

#include <sqlite3.h>

#include <array>
#include <chrono>
#include <cstring>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>


namespace logweaver::impl::daemon {

    namespace {

        namespace fs = std::filesystem;
        using Connection = std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)>;
        using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
        constexpr auto integer_max = std::numeric_limits<sqlite3_int64>::max();

        constexpr auto original_schema = R"(
            CREATE TABLE checkpoints (
                storage_id BLOB NOT NULL,
                ring INTEGER NOT NULL,
                counter INTEGER NOT NULL,
                record_crc INTEGER NOT NULL,
                PRIMARY KEY (storage_id, ring)
            ) STRICT, WITHOUT ROWID;

            CREATE TABLE events (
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
                severity INTEGER NOT NULL,
                tag TEXT NOT NULL,
                message TEXT NOT NULL,
                format TEXT NOT NULL,
                blob BLOB NOT NULL,
                PRIMARY KEY (storage_id, counter)
            ) STRICT, WITHOUT ROWID;
            CREATE INDEX events_utc_ns ON events (utc_ns);
        )";

        constexpr auto create_state = R"(CREATE TABLE database_state (
            id INTEGER PRIMARY KEY CHECK (id = 1),
            last_batch_id INTEGER NOT NULL CHECK (last_batch_id >= 0)
        ) STRICT)";

        // ALTER supplies zero to historical rows. Reject the same default
        // on new inserts, including those from a pre-upgrade daemon.
        constexpr auto require_batch = R"(CREATE TRIGGER events_require_batch
            BEFORE INSERT ON events WHEN NEW.batch_id <= 0
            BEGIN SELECT RAISE(ABORT, 'A positive batch_id is required'); END)";

        constexpr auto read_batch = "SELECT last_batch_id FROM database_state WHERE id=1";

        struct EventKey {
            std::array<std::byte, 16> storage_id;
            counter_t counter;
        };

        using CleanupBatch = std::array<EventKey, 5000>;

        constexpr auto counter_floor = R"(
            SELECT MAX(value) FROM (
                SELECT MAX(counter) AS value FROM checkpoints WHERE storage_id=?1
                UNION ALL SELECT MAX(counter) FROM events WHERE storage_id=?1
            ) HAVING MAX(value) IS NOT NULL
        )";

        // Read the ring's progress and only those other checkpoints
        // that could identify an input record, even after retention.
        constexpr auto relevant_checkpoints = R"(
            SELECT c.ring, c.counter, c.record_crc, e.record_crc
            FROM checkpoints c LEFT JOIN events e
              ON e.storage_id=c.storage_id AND e.counter=c.counter
            WHERE c.storage_id=? AND (c.ring=? OR c.counter BETWEEN ? AND ?)
        )";

        constexpr auto insert_event = R"(
            INSERT INTO events (storage_id, counter, ring, received_ns, time_base, monotonic_ns, utc_ns,
                                hostname, process, pid, tid, severity, tag, message, format, blob, record_crc, batch_id)
            VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
            ON CONFLICT (storage_id, counter) DO NOTHING
        )";

        constexpr auto advance_checkpoint = R"(
            INSERT INTO checkpoints (storage_id, ring, counter, record_crc) VALUES (?, ?, ?, ?)
            ON CONFLICT (storage_id, ring) DO UPDATE SET
                counter = excluded.counter, record_crc = excluded.record_crc
            WHERE excluded.counter > checkpoints.counter
        )";


        void check(sqlite3* db, int code)
        {
            if (code != SQLITE_OK)
                throw DatabaseError(std::string("SQLite: ") + (db ? sqlite3_errmsg(db) : sqlite3_errstr(code)));
        }

        void execute(sqlite3* db, const char* sql)
        {
            check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr));
        }

        void initialize_schema(sqlite3* db);

        Connection open_file(const fs::path& path)
        {
            sqlite3* handle{};
            const auto filename = path.u8string();
            const auto code = sqlite3_open_v2(reinterpret_cast<const char*>(filename.c_str()), &handle,
                                              SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
            Connection db(handle, sqlite3_close_v2);
            check(handle, code);
            // Let brief readers finish before treating lock contention as an outage.
            check(handle, sqlite3_busy_timeout(handle, 100));
            bool wal{};
            check(handle, sqlite3_exec(handle, "PRAGMA journal_mode = WAL",
                [](void* result, int columns, char** values, char**) {
                    *static_cast<bool*>(result) = columns == 1 && values[0] &&
                        sqlite3_stricmp(values[0], "wal") == 0;
                    return 0;
                }, &wal, nullptr));
            if (!wal)
                throw DatabaseError("SQLite WAL unavailable");
            execute(handle, "PRAGMA synchronous = FULL");
            initialize_schema(handle);
            return db;
        }

        Statement prepare(sqlite3* db, const char* sql)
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

            void read_key(EventKey& key) const
            {
                // Preserve the UUID's serialized byte order across SELECT and DELETE.
                if (sqlite3_column_type(stmt_, 0) != SQLITE_BLOB ||
                    sqlite3_column_bytes(stmt_, 0) != static_cast<int>(key.storage_id.size()))
                    throw ConsistencyError("Invalid SQLite storage UUID");
                const auto* bytes = sqlite3_column_blob(stmt_, 0);
                if (!bytes)
                    throw DatabaseError("Cannot read SQLite storage UUID");
                std::memcpy(key.storage_id.data(), bytes, key.storage_id.size());
                key.counter = counter(1);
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

        // The old and new layouts differ only in the last event column.
        constexpr Column checkpoints[] = {
            {"storage_id", "BLOB", 1}, {"ring", "INTEGER", 2}, {"counter", "INTEGER"}, {"record_crc", "INTEGER"}
        };
        constexpr Column events[] = {
            {"storage_id", "BLOB", 1}, {"counter", "INTEGER", 2}, {"record_crc", "INTEGER"}, {"ring", "INTEGER"},
            {"received_ns", "INTEGER"}, {"time_base", "INTEGER"}, {"monotonic_ns", "INTEGER"}, {"utc_ns", "INTEGER"},
            {"hostname", "TEXT"}, {"process", "TEXT"}, {"pid", "INTEGER"}, {"tid", "INTEGER"},
            {"severity", "INTEGER"}, {"tag", "TEXT"}, {"message", "TEXT"}, {"format", "TEXT"},
            {"blob", "BLOB"}, {"batch_id", "INTEGER"}
        };

        // The INTEGER PRIMARY KEY aliases rowid. SQLite reports pk=1 but
        // notnull=0 for this declaration without an explicit NOT NULL.
        constexpr Column state[] = {{"id", "INTEGER", 1, false}, {"last_batch_id", "INTEGER"}};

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
                    query.integer(2) != column.key_position || query.integer(3) != column.not_null || query.integer(4) ||
                    (column.name == "batch_id" ? query.string(5) != "0" : !query.is_null(5)))
                    throw DatabaseError("Unsupported SQLite column " + std::string(name) + "." + std::string(column.name));
            }
            if (query.next())
                throw DatabaseError("Unexpected SQLite columns in " + std::string(name));
        }

        void validate_index(sqlite3* db, std::string_view index, std::string_view column)
        {
            const auto statement = prepare(db, R"(
                SELECT c.name FROM pragma_index_list('events') i JOIN pragma_index_info(i.name) c
                WHERE i.name=? AND NOT i.[unique] AND NOT i.partial
            )");
            Execution query(statement);
            query.text(1, index);
            if (!query.next() || query.string(0) != column || query.next())
                throw DatabaseError("Missing or invalid SQLite index " + std::string(index));
        }

        // Column metadata omits CHECK expressions and the trigger program.
        // Reuse the creation definitions as the sole source of those rules.
        void validate_definition(sqlite3* db, std::string_view type, std::string_view name,
                                 std::string_view table, std::string_view expected)
        {
            const auto statement = prepare(db, "SELECT sql FROM main.sqlite_schema "
                                               "WHERE type=?1 AND name=?2 AND tbl_name=?3");
            Execution query(statement);
            query.text(1, type);
            query.text(2, name);
            query.text(3, table);
            if (!query.next() || !ddl::same_definition(query.string(0), expected))
                throw DatabaseError("Missing or invalid SQLite definition for " + std::string(name));
        }

        void initialize_schema(sqlite3* db)
        {
            constexpr auto version = "PRAGMA user_version";
            // Recheck after reserving the writer slot in case another opener
            // just upgraded the file. Ordinary reopens only need a read view.
            Transaction transaction(db, scalar(db, version) == 0 ? "BEGIN IMMEDIATE" : "BEGIN");
            const auto current = scalar(db, version);
            if (current != 0 && current != 1)
                throw DatabaseError("Unsupported SQLite schema version " + std::to_string(current));
            if (!current && !scalar(db, "SELECT EXISTS(SELECT 1 FROM sqlite_schema)"))
                execute(db, original_schema);

            validate_table(db, "checkpoints", checkpoints);
            const std::span<const Column> layout = events;
            validate_table(db, "events", current ? layout : layout.first(layout.size() - 1));
            validate_index(db, "events_utc_ns", "utc_ns");
            if (!current) {
                execute(db, "ALTER TABLE events ADD COLUMN batch_id INTEGER NOT NULL DEFAULT 0 CHECK(batch_id>=0)");
                execute(db, "CREATE INDEX events_batch_id ON events(batch_id)");
                execute(db, create_state);
                execute(db, "INSERT INTO database_state(id,last_batch_id) VALUES(1,0)");
                execute(db, require_batch);
                execute(db, "PRAGMA user_version=1");
            }
            validate_index(db, "events_batch_id", "batch_id");
            validate_table(db, "database_state", state, Layout::rowid);
            validate_definition(db, "table", "database_state", "database_state", create_state);
            validate_definition(db, "trigger", "events_require_batch", "events", require_batch);
            if (!scalar(db, R"(
                SELECT (SELECT count(*) FROM database_state)=1 AND EXISTS(
                    SELECT 1 FROM database_state WHERE id=1 AND last_batch_id>=0
                      AND NOT EXISTS(SELECT 1 FROM events WHERE batch_id>last_batch_id)
                      AND NOT EXISTS(SELECT 1 FROM events WHERE batch_id<0)
                )
            )"))
                throw DatabaseError("Missing or inconsistent SQLite batch watermark");
            transaction.commit();
        }

        sqlite3_int64 checked_key(std::uint64_t value, const char* name)
        {
            if (value > integer_max)
                throw std::overflow_error(std::string(name) + " exceeds SQLite INTEGER range");
            return static_cast<sqlite3_int64>(value);
        }

        sqlite3_int64 reception_time()
        {
            using namespace std::chrono;
            const auto now = system_clock::now().time_since_epoch();
            const auto whole = floor<seconds>(now);
            const auto fraction = duration_cast<nanoseconds>(now - whole).count();
            constexpr auto billion = 1'000'000'000LL;
            if (whole.count() < 0 || whole.count() > (integer_max - fraction) / billion)
                throw std::overflow_error("Reception time outside SQLite nanosecond range");
            return whole.count() * billion + fraction;
        }

        struct Event {
            sqlite3_int64 counter;
            sqlite3_int64 time_base;
            sqlite3_int64 monotonic_ns;
            sqlite3_int64 utc_ns;
            sqlite3_int64 pid;
            sqlite3_int64 tid;
            std::string diagnostic;

            Event(const Record& record, sqlite3_int64 received)
                : counter(checked_key(record.counter(), "counter"))
            {
                time_base = field("time_base", record.time_base());
                monotonic_ns = field("monotonic_ns", record.monotonic_ns());
                // Only add representable components. Their sum fits uint64_t.
                if (diagnostic.empty() && time_base > integer_max - monotonic_ns)
                    reject("utc_ns", record.time_base() + record.monotonic_ns());
                utc_ns = diagnostic.empty() ? time_base + monotonic_ns : received;
                pid = field("pid", record.pid());
                tid = field("tid", record.tid());
            }

        private:
            void reject(const char* name, std::uint64_t value)
            {
                if (!diagnostic.empty())
                    diagnostic += ". ";
                diagnostic += name;
                diagnostic += '=';
                diagnostic += std::to_string(value);
                diagnostic += " exceeds the signed 64-bit SQLite INTEGER range";
            }

            sqlite3_int64 field(const char* name, std::uint64_t value)
            {
                if (value <= integer_max)
                    return static_cast<sqlite3_int64>(value);
                reject(name, value);
                return 0;
            }
        };

    } // namespace


    struct SQLiteDatabase::Impl {
        SQLiteSettings settings;
        Connection db;
        Statement read;
        Statement progress;
        Statement maximum;
        Statement lookup;
        Statement insert;
        Statement advance;
        Statement watermark;
        Statement publish;
        Statement select_keys{nullptr, sqlite3_finalize};
        Statement delete_event{nullptr, sqlite3_finalize};
        std::unique_ptr<CleanupBatch> batch;
        sqlite3_int64 cutoff_day{-1};
        sqlite3_int64 cutoff_ns{};

        Impl(const fs::path& directory, SQLiteSettings options)
            : settings(options), db(open_file(directory / "logweaver.db")),
              read(prepare(db.get(), "SELECT counter, record_crc FROM checkpoints WHERE storage_id=? AND ring=?")),
              progress(prepare(db.get(), relevant_checkpoints)),
              maximum(prepare(db.get(), counter_floor)),
              lookup(prepare(db.get(), "SELECT record_crc FROM events WHERE storage_id=? AND counter=?")),
              insert(prepare(db.get(), insert_event)), advance(prepare(db.get(), advance_checkpoint)),
              watermark(prepare(db.get(), read_batch)),
              publish(prepare(db.get(), "UPDATE database_state SET last_batch_id=? WHERE id=1 AND last_batch_id=?"))
        {
            if (settings.retention_days) {
                select_keys = prepare(db.get(), retention::select_keys);
                delete_event = prepare(db.get(), retention::delete_event);
                batch = std::make_unique_for_overwrite<CleanupBatch>();
            }
        }

        // Compute midnight UTC once per calendar day. A retention period
        // reaching back to the epoch cannot expire any supported timestamp.
        sqlite3_int64 cutoff()
        {
            constexpr sqlite3_int64 day_ns = 86'400'000'000'000;
            const auto today = reception_time() / day_ns;
            if (today != cutoff_day) {
                cutoff_day = today;
                cutoff_ns = settings.retention_days >= static_cast<std::uint64_t>(today)
                    ? 0 : (today - static_cast<sqlite3_int64>(settings.retention_days)) * day_ns;
            }
            return cutoff_ns;
        }

        bool append(Uuid id, sqlite3_int64 ring, sqlite3_int64 received, const Record& record, batch_id_t batch_id)
        {
            const Event event(record, received);
            Execution row(insert);
            const bool diagnostic = !event.diagnostic.empty();
            row.uuid(id);
            row.number(2, event.counter);
            row.number(3, ring);
            row.number(4, received);
            row.number(5, event.time_base);
            row.number(6, event.monotonic_ns);
            row.number(7, event.utc_ns);
            row.text(8, record.hostname());
            row.text(9, record.process());
            row.number(10, event.pid);
            row.number(11, event.tid);
            row.number(12, static_cast<sqlite3_int64>(diagnostic ? Severity::system : record.severity()));
            row.text(13, diagnostic ? "logweaverd" : record.tag());
            row.text(14, diagnostic ? std::string_view{event.diagnostic} : record.message());
            row.text(15, record.format());
            row.blob(16, record.blob());
            row.number(17, record.crc());
            row.number(18, batch_id);
            row.run();
            return sqlite3_changes(db.get()) != 0;
        }
    };


    SQLiteDatabase::SQLiteDatabase(const fs::path& directory, SQLiteSettings settings)
    {
        try {
            fs::create_directories(directory);
            impl_ = std::make_unique<Impl>(directory, settings);
        } catch (const fs::filesystem_error& error) {
            throw DatabaseError(error.what());
        }
    }

    SQLiteDatabase::~SQLiteDatabase() = default;

    batch_id_t SQLiteDatabase::last_batch_id()
    {
        Execution query(impl_->watermark);
        if (!query.next())
            throw DatabaseError("Missing SQLite batch watermark");
        const auto value = query.integer(0);
        if (value < 0)
            throw DatabaseError("Invalid SQLite batch watermark");
        return value;
    }

    Checkpoint SQLiteDatabase::checkpoint(Uuid id, std::size_t ring)
    {
        Execution query(impl_->read);
        query.uuid(id);
        query.number(2, checked_key(ring, "ring"));
        return query.next() ? Checkpoint{query.counter(), query.crc(1)} : Checkpoint{};
    }


    counter_t SQLiteDatabase::maximum_counter(Uuid id)
    {
        Execution query(impl_->maximum);
        query.uuid(id);
        return query.next() ? query.counter() : 0;
    }


    std::optional<std::uint32_t> SQLiteDatabase::event_crc(Uuid id, counter_t counter)
    {
        Execution query(impl_->lookup);
        query.uuid(id);
        query.number(2, checked_key(counter, "counter"));
        if (query.next())
            return query.crc();
        return std::nullopt;
    }


    StoreResult SQLiteDatabase::store(Uuid id, std::size_t ring, const RingSnapshot& snapshot,
                                      const CheckpointCrcs& restored)
    {
        if (snapshot.empty())
            return {};

        const auto first = snapshot.front().counter();
        const auto last = checked_key(snapshot.cursor().counter, "counter");
        const auto index = checked_key(ring, "ring");
        const auto received = reception_time();
        Transaction transaction(impl_->db.get(), "BEGIN IMMEDIATE");
        const auto previous = last_batch_id();
        const batch_id_t candidate = previous == integer_max ? 0 : previous + 1;
        bool inserted{};
        CheckpointCrcs evidence;
        counter_t committed{};
        {
            Execution query(impl_->progress);
            query.uuid(id);
            query.number(2, index);
            query.number(3, checked_key(first, "counter"));
            query.number(4, last);
            while (query.next()) {
                const auto source = query.integer(0);
                if (source < 0)
                    throw ConsistencyError("Invalid SQLite ring");
                const Checkpoint saved{query.counter(1), query.crc(2)};
                // Never replace a contradictory checkpoint with a clean
                // suffix, even when the old counter is outside the input.
                const auto source_ring = static_cast<std::size_t>(source);
                if (!query.is_null(3) && query.crc(3) != saved.record_crc)
                    throw ConsistencyError("checkpoint CRC mismatch", source_ring, saved.counter,
                                           saved.record_crc, query.crc(3));
                if (source == index)
                    committed = saved.counter;
                if (saved.counter >= first && saved.counter <= snapshot.cursor().counter)
                    evidence.add(source_ring, saved);
            }
        }

        StoreResult result;
        auto tail_crc = snapshot.back().crc();
        for (const auto record : snapshot) {
            const auto counter = record.counter();
            const auto exact = restored.find(counter);
            const auto current = evidence.find(counter);
            const bool fresh = counter > committed && !exact && !current;
            if (fresh && candidate && impl_->append(id, index, received, record, candidate)) {
                inserted = true;
                continue;
            }

            // At exhaustion a key from another ring may still be a retry
            // or collision. Resolve it before rejecting a new identity.
            const auto original = current ? current : event_crc(id, counter);
            if (!original && fresh && !candidate)
                throw DatabaseError("SQLite ingestion batch identifiers exhausted");
            if (!original && fresh)
                throw ConsistencyError("Missing SQLite identity counter=" + std::to_string(counter));
            if (original && exact && *original != *exact)
                throw ConsistencyError("checkpoint CRC mismatch", ring, counter, *exact, *original);
            if (original || exact) {
                const auto authoritative = original ? *original : *exact;
                result.compare(record, authoritative);
                if (counter == snapshot.cursor().counter)
                    tail_crc = authoritative;
            }
        }

        if (inserted) {
            Execution update(impl_->publish);
            update.number(1, candidate);
            update.number(2, previous);
            update.run();
            if (sqlite3_changes(impl_->db.get()) != 1)
                throw DatabaseError("SQLite batch watermark update failed");
        }
        if (snapshot.cursor().counter > committed) {
            Execution update(impl_->advance);
            update.uuid(id);
            update.number(2, index);
            update.number(3, last);
            update.number(4, tail_crc);
            update.run();
            if (!sqlite3_changes(impl_->db.get()))
                throw DatabaseError("SQLite checkpoint update failed");
        }
        transaction.commit();
        return result;
    }


    bool SQLiteDatabase::maintain()
    {
        if (!impl_->settings.retention_days)
            return false;

        const auto cutoff = impl_->cutoff();
        if (!cutoff)
            return false;

        // Keep the snapshot consistent without reserving the writer slot
        // until the first DELETE. An empty pass stays read-only.
        Transaction transaction(impl_->db.get(), "BEGIN DEFERRED");
        auto& batch = *impl_->batch;
        std::size_t count{};
        {
            Execution query(impl_->select_keys);
            query.number(1, cutoff);
            query.number(2, batch.size());
            while (count < batch.size() && query.next())
                query.read_key(batch[count++]);
        }

        for (std::size_t i = 0; i < count; ++i) {
            Execution remove(impl_->delete_event);
            remove.blob(1, batch[i].storage_id);
            remove.number(2, batch[i].counter);
            remove.run();
            if (sqlite3_changes(impl_->db.get()) != 1)
                throw DatabaseError("SQLite retention delete failed");
        }
        transaction.commit();
        return count == batch.size();
    }

} // namespace logweaver::impl::daemon
