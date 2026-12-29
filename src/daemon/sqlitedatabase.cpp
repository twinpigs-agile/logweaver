// File: src/daemon/sqlitedatabase.cpp
#include "sqlitedatabase.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <limits>
#include <list>
#include <stdexcept>
#include <string>


namespace logweaver::impl::daemon {

    namespace {

        namespace fs = std::filesystem;
        using Connection = std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)>;
        using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;
        constexpr auto integer_max = std::numeric_limits<sqlite3_int64>::max();
        constexpr sqlite3_int64 ns_per_day = 86'400'000'000'000;

        constexpr auto metadata_schema = R"(
            CREATE TABLE IF NOT EXISTS checkpoints (
                storage_id BLOB NOT NULL,
                ring INTEGER NOT NULL,
                counter INTEGER NOT NULL,
                PRIMARY KEY (storage_id, ring)
            ) STRICT, WITHOUT ROWID;
            CREATE TABLE IF NOT EXISTS reception_routed (
                storage_id BLOB NOT NULL,
                counter INTEGER NOT NULL,
                PRIMARY KEY (storage_id, counter)
            ) STRICT, WITHOUT ROWID;
        )";

        constexpr auto event_schema = R"(
            CREATE TABLE IF NOT EXISTS events (
                storage_id BLOB NOT NULL,
                counter INTEGER NOT NULL,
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
            CREATE INDEX IF NOT EXISTS events_utc_ns ON events (utc_ns);
        )";

        constexpr auto insert_event = R"(
            INSERT INTO events (storage_id, counter, ring, received_ns, time_base, monotonic_ns, utc_ns,
                                hostname, process, pid, tid, severity, tag, message, format, blob)
            VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
            ON CONFLICT (storage_id, counter) DO NOTHING
        )";

        constexpr auto advance_checkpoint = R"(
            INSERT INTO checkpoints (storage_id, ring, counter) VALUES (?, ?, ?)
            ON CONFLICT (storage_id, ring) DO UPDATE SET counter = excluded.counter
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

        Connection open_file(const fs::path& path, const char* schema)
        {
            sqlite3* handle{};
            const auto filename = path.u8string();
            const auto code = sqlite3_open_v2(reinterpret_cast<const char*>(filename.c_str()), &handle,
                                              SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
            Connection db(handle, sqlite3_close_v2);
            check(handle, code);
            // Let brief readers finish before treating lock contention as an outage.
            check(handle, sqlite3_busy_timeout(handle, 100));
            execute(handle, "PRAGMA synchronous = FULL");
            execute(handle, schema);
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

            counter_t read_counter() const
            {
                const auto code = sqlite3_step(stmt_);
                if (code == SQLITE_DONE)
                    return 0;
                if (code != SQLITE_ROW)
                    check(db_, code);

                if (sqlite3_column_type(stmt_, 0) != SQLITE_INTEGER)
                    throw DatabaseError("Invalid SQLite checkpoint");
                const auto value = sqlite3_column_int64(stmt_, 0);
                if (value < 0)
                    throw DatabaseError("Invalid SQLite checkpoint");
                return static_cast<counter_t>(value);
            }

        private:
            sqlite3_stmt* stmt_;
            sqlite3* db_;
        };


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
            bool use_reception;
            std::string diagnostic;

            Event(const Record& record, sqlite3_int64 received)
                : counter(checked_key(record.counter(), "counter"))
            {
                time_base = field("time_base", record.time_base());
                monotonic_ns = field("monotonic_ns", record.monotonic_ns());
                // Only add representable components. Their sum fits uint64_t.
                if (diagnostic.empty() && time_base > integer_max - monotonic_ns)
                    reject("utc_ns", record.time_base() + record.monotonic_ns());
                use_reception = !diagnostic.empty();
                utc_ns = use_reception ? received : time_base + monotonic_ns;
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

        fs::path day_file(std::uint64_t index)
        {
            using namespace std::chrono;
            const year_month_day date{sys_days{days{static_cast<days::rep>(index)}}};
            char filename[32];
            const auto length = std::snprintf(filename, sizeof(filename), "%04d-%02u-%02u.db",
                                              int(date.year()), unsigned(date.month()), unsigned(date.day()));
            if (length != 13)
                throw std::runtime_error("Invalid SQLite event date");
            return filename;
        }


        struct Daily {
            std::uint64_t day;
            std::uint64_t last_used;
            Connection db;
            Statement insert;
            Statement claim{nullptr, sqlite3_finalize};

            Daily(const fs::path& directory, std::uint64_t index, std::uint64_t sequence)
                : day(index), last_used(sequence),
                  db(open_file(directory / day_file(index), event_schema)),
                  insert(prepare(db.get(), insert_event))
            {}

            // A retry after UTC midnight can choose a different daily file.
            // Claim only reception-routed identities in the very same SQLite
            // transaction as their diagnostic, so rollback frees the claim.
            bool claim_reception(sqlite3* metadata, Uuid id, sqlite3_int64 counter)
            {
                if (!claim) {
                    const auto attach = prepare(db.get(), "ATTACH DATABASE ? AS routing");
                    Execution bind(attach);
                    bind.text(1, sqlite3_db_filename(metadata, "main"));
                    bind.run();
                    claim = prepare(db.get(), "INSERT INTO routing.reception_routed(storage_id, counter) "
                                              "VALUES (?, ?) ON CONFLICT(storage_id, counter) DO NOTHING");
                }
                Execution key(claim);
                key.uuid(id);
                key.number(2, counter);
                key.run();
                return sqlite3_changes(db.get()) != 0;
            }

            void append(sqlite3* metadata, Uuid id, sqlite3_int64 ring, sqlite3_int64 received,
                        const Record& record, const Event& event)
            {
                if (sqlite3_get_autocommit(db.get()))
                    execute(db.get(), "BEGIN IMMEDIATE");
                if (event.use_reception && !claim_reception(metadata, id, event.counter))
                    return;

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
                row.run();
            }

            void commit()
            {
                if (!sqlite3_get_autocommit(db.get()))
                    execute(db.get(), "COMMIT");
                if (claim) {
                    claim.reset();
                    execute(db.get(), "DETACH DATABASE routing");
                }
            }
        };

    } // namespace


    struct SQLiteDatabase::Impl {
        fs::path directory;
        SQLiteSettings settings;
        Connection metadata;
        Statement read;
        Statement advance;
        std::uint64_t sequence{};
        std::list<Daily> files; // Most recently used first.

        Impl(const fs::path& path, SQLiteSettings options)
            : directory(fs::absolute(path)), settings(options),
              metadata(open_file(directory / "metadata.db", metadata_schema)),
              read(prepare(metadata.get(), "SELECT counter FROM checkpoints WHERE storage_id=? AND ring=?")),
              advance(prepare(metadata.get(), advance_checkpoint))
        {}

        Daily& select(std::uint64_t day)
        {
            if (sequence == std::numeric_limits<std::uint64_t>::max())
                throw std::overflow_error("SQLite event sequence exhausted");
            ++sequence;
            const auto found = std::ranges::find(files, day, &Daily::day);
            const bool hit = found != files.end();
            if (hit) {
                found->last_used = sequence;
                files.splice(files.begin(), files, found);
            }

            while (!files.empty() &&
                   (sequence - files.back().last_used > settings.max_idle_events ||
                    (!hit && files.size() >= settings.max_open_databases))) {
                files.back().commit();
                files.pop_back();
            }
            if (!hit)
                files.emplace_front(directory, day, sequence);
            return files.front();
        }
    };


    SQLiteDatabase::SQLiteDatabase(const fs::path& directory, SQLiteSettings settings)
    {
        if (!settings.max_open_databases)
            throw std::invalid_argument("SQLite daily database capacity must be positive");
        try {
            fs::create_directories(directory);
            impl_ = std::make_unique<Impl>(directory, settings);
        } catch (const fs::filesystem_error& error) {
            throw DatabaseError(error.what());
        }
    }

    SQLiteDatabase::~SQLiteDatabase() = default;


    counter_t SQLiteDatabase::checkpoint(Uuid id, std::size_t ring)
    {
        Execution query(impl_->read);
        query.uuid(id);
        query.number(2, checked_key(ring, "ring"));
        return query.read_counter();
    }


    void SQLiteDatabase::store(Uuid id, std::size_t ring, const RingSnapshot& snapshot)
    {
        if (snapshot.empty())
            return;

        // A validated snapshot has increasing counters. Reject an impossible
        // checkpoint before eviction could commit part of this snapshot.
        const auto last = checked_key(snapshot.cursor().counter, "counter");
        const auto index = checked_key(ring, "ring");
        const auto received = reception_time();
        try {
            for (const auto& record : snapshot) {
                const Event event(record, received);
                const auto day = static_cast<std::uint64_t>(event.utc_ns / ns_per_day);
                impl_->select(day).append(impl_->metadata.get(), id, index, received, record, event);
            }
            for (auto& file : impl_->files)
                file.commit();

            // This single autocommit statement is the final publication step.
            Execution update(impl_->advance);
            update.uuid(id);
            update.number(2, index);
            update.number(3, last);
            update.run();
        } catch (...) {
            // Finalize statements and close connections. SQLite rolls back
            // any open transactions, including a failed COMMIT, on close.
            impl_->files.clear();
            throw;
        }
    }

} // namespace logweaver::impl::daemon
