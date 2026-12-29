// File: src/daemon/sqlitedatabase.cpp
#include "sqlitedatabase.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <charconv>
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

        constexpr auto metadata_schema = R"(
            CREATE TABLE IF NOT EXISTS checkpoints (
                storage_id BLOB NOT NULL,
                ring ANY NOT NULL,
                counter ANY NOT NULL,
                PRIMARY KEY (storage_id, ring)
            ) STRICT, WITHOUT ROWID;
        )";

        constexpr auto event_schema = R"(
            CREATE TABLE IF NOT EXISTS events (
                storage_id BLOB NOT NULL,
                counter ANY NOT NULL,
                time_base ANY NOT NULL,
                monotonic_ns ANY NOT NULL,
                utc_ns ANY NOT NULL,
                hostname TEXT NOT NULL,
                process TEXT NOT NULL,
                pid ANY NOT NULL,
                tid ANY NOT NULL,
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
            INSERT INTO events (storage_id, counter, time_base, monotonic_ns, utc_ns,
                                hostname, process, pid, tid, severity, tag, message, format, blob)
            VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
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
                throw std::runtime_error(std::string("SQLite: ") + (db ? sqlite3_errmsg(db) : sqlite3_errstr(code)));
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

            // STRICT ANY preserves ordinary integers and larger values without
            // REAL conversion. All overflow values sort after INTEGERs and
            // compare lexically in fixed-width decimal, including 65-bit UTC.
            void number(int index, std::uint64_t a, std::uint64_t b = 0) const
            {
                constexpr auto limit = static_cast<std::uint64_t>(std::numeric_limits<sqlite3_int64>::max());
                if (a <= limit && b <= limit - a) {
                    check(db_, sqlite3_bind_int64(stmt_, index, static_cast<sqlite3_int64>(a + b)));
                    return;
                }

                const auto units = a % 10 + b % 10;
                const auto tens = a / 10 + b / 10 + units / 10;
                char digits[21];
                std::snprintf(digits, sizeof(digits), "%019llu%u",
                              static_cast<unsigned long long>(tens), static_cast<unsigned>(units % 10));
                check(db_, sqlite3_bind_text(stmt_, index, digits, 20, SQLITE_TRANSIENT));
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

                if (sqlite3_column_type(stmt_, 0) == SQLITE_INTEGER) {
                    const auto value = sqlite3_column_int64(stmt_, 0);
                    if (value >= 0)
                        return static_cast<counter_t>(value);
                } else if (sqlite3_column_type(stmt_, 0) == SQLITE_TEXT) {
                    const auto start = reinterpret_cast<const char*>(sqlite3_column_text(stmt_, 0));
                    if (start && sqlite3_column_bytes(stmt_, 0) == 20) {
                        counter_t value{};
                        const auto parsed = std::from_chars(start, start + 20, value);
                        if (parsed.ec == std::errc{} && parsed.ptr == start + 20 &&
                            value > static_cast<counter_t>(std::numeric_limits<sqlite3_int64>::max()))
                            return value;
                    }
                }
                throw std::runtime_error("Invalid SQLite checkpoint");
            }

        private:
            sqlite3_stmt* stmt_;
            sqlite3* db_;
        };


        std::uint64_t utc_day(const Record& record) noexcept
        {
            constexpr std::uint64_t day = 86'400'000'000'000;
            const auto a = record.time_base();
            const auto b = record.monotonic_ns();
            return a / day + b / day + (a % day + b % day) / day;
        }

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

            Daily(const fs::path& directory, std::uint64_t index, std::uint64_t sequence)
                : day(index), last_used(sequence),
                  db(open_file(directory / day_file(index), event_schema)),
                  insert(prepare(db.get(), insert_event))
            {}

            void append(Uuid id, const Record& record)
            {
                if (sqlite3_get_autocommit(db.get()))
                    execute(db.get(), "BEGIN IMMEDIATE");

                Execution row(insert);
                row.uuid(id);
                row.number(2, record.counter());
                row.number(3, record.time_base());
                row.number(4, record.monotonic_ns());
                row.number(5, record.time_base(), record.monotonic_ns());
                row.text(6, record.hostname());
                row.text(7, record.process());
                row.number(8, record.pid());
                row.number(9, record.tid());
                row.number(10, static_cast<unsigned>(record.severity()));
                row.text(11, record.tag());
                row.text(12, record.message());
                row.text(13, record.format());
                row.blob(14, record.blob());
                row.run();
            }

            void commit()
            {
                if (!sqlite3_get_autocommit(db.get()))
                    execute(db.get(), "COMMIT");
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
        fs::create_directories(directory);
        impl_ = std::make_unique<Impl>(directory, settings);
    }

    SQLiteDatabase::~SQLiteDatabase() = default;


    counter_t SQLiteDatabase::checkpoint(Uuid id, std::size_t ring)
    {
        Execution query(impl_->read);
        query.uuid(id);
        query.number(2, ring);
        return query.read_counter();
    }


    void SQLiteDatabase::store(Uuid id, std::size_t ring, const RingSnapshot& snapshot)
    {
        if (snapshot.empty())
            return;

        try {
            for (const auto& record : snapshot)
                impl_->select(utc_day(record)).append(id, record);
            for (auto& file : impl_->files)
                file.commit();

            // This single autocommit statement is the final publication step.
            Execution update(impl_->advance);
            update.uuid(id);
            update.number(2, ring);
            update.number(3, snapshot.cursor().counter);
            update.run();
        } catch (...) {
            // Finalize statements and close connections. SQLite rolls back
            // any open transactions, including a failed COMMIT, on close.
            impl_->files.clear();
            throw;
        }
    }

} // namespace logweaver::impl::daemon
