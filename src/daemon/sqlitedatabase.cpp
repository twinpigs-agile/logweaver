// File: src/daemon/sqlitedatabase.cpp
// SPDX-License-Identifier: GPL-3.0-only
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
        constexpr auto integer_max = std::numeric_limits<sqlite3_int64>::max();

        constexpr auto metadata_schema = R"(
            CREATE TABLE IF NOT EXISTS checkpoints (
                storage_id BLOB NOT NULL,
                ring INTEGER NOT NULL,
                counter INTEGER NOT NULL,
                record_crc INTEGER NOT NULL,
                PRIMARY KEY (storage_id, ring)
            ) STRICT, WITHOUT ROWID;
            CREATE TABLE IF NOT EXISTS reception_routed (
                storage_id BLOB NOT NULL,
                counter INTEGER NOT NULL,
                record_crc INTEGER NOT NULL,
                PRIMARY KEY (storage_id, counter)
            ) STRICT, WITHOUT ROWID;
        )";

        constexpr auto catalog_schema = R"(
            CREATE TABLE partition_catalog (
                storage_id BLOB NOT NULL,
                partition_id INTEGER NOT NULL,
                time_from INTEGER NOT NULL,
                time_to INTEGER,
                min_counter INTEGER NOT NULL,
                max_counter INTEGER NOT NULL,
                PRIMARY KEY (storage_id, partition_id)
            ) STRICT, WITHOUT ROWID;
            CREATE TABLE catalog_state (
                id INTEGER PRIMARY KEY CHECK(id=1),
                entries INTEGER NOT NULL,
                checksum INTEGER NOT NULL
            ) STRICT;
        )";

        constexpr auto extend_range = R"(
            INSERT INTO routing.partition_catalog(storage_id, partition_id, time_from, time_to, min_counter, max_counter)
            VALUES (?1, ?2, ?2, ?3, ?4, ?5)
            ON CONFLICT(storage_id, partition_id) DO UPDATE SET
                min_counter = MIN(min_counter, excluded.min_counter),
                max_counter = MAX(max_counter, excluded.max_counter)
            WHERE time_from = excluded.time_from AND time_to IS excluded.time_to
        )";

        constexpr auto event_schema = R"(
            CREATE TABLE IF NOT EXISTS events (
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
            CREATE INDEX IF NOT EXISTS events_utc_ns ON events (utc_ns);
        )";

        constexpr auto insert_event = R"(
            INSERT INTO events (storage_id, counter, ring, received_ns, time_base, monotonic_ns, utc_ns,
                                hostname, process, pid, tid, severity, tag, message, format, blob, record_crc)
            VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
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
            // A multi-file commit needs rollback journals on disk for both
            // databases. WAL does not make attached database commits atomic.
            bool rollback_journal{};
            check(handle, sqlite3_exec(handle, "PRAGMA journal_mode = DELETE",
                [](void* result, int columns, char** values, char**) {
                    *static_cast<bool*>(result) = columns == 1 && values[0] &&
                        sqlite3_stricmp(values[0], "delete") == 0;
                    return 0;
                }, &rollback_journal, nullptr));
            if (!rollback_journal)
                throw DatabaseError("SQLite rollback journaling unavailable");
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

            Uuid uuid() const
            {
                if (sqlite3_column_type(stmt_, 0) != SQLITE_BLOB || sqlite3_column_bytes(stmt_, 0) != 16)
                    throw ConsistencyError("Invalid SQLite storage UUID");
                const auto* bytes = static_cast<const unsigned char*>(sqlite3_column_blob(stmt_, 0));
                if (!bytes)
                    throw DatabaseError("Cannot read SQLite storage UUID");
                Uuid id{};
                for (unsigned i = 0; i < 8; ++i) {
                    id.high = (id.high << 8) | bytes[i];
                    id.low = (id.low << 8) | bytes[i + 8];
                }
                return id;
            }

            void number(int index, sqlite3_int64 value) const
            {
                check(db_, sqlite3_bind_int64(stmt_, index, value));
            }

            void nullable_integer(int index, std::optional<sqlite3_int64> value) const
            {
                if (value)
                    number(index, *value);
                else
                    check(db_, sqlite3_bind_null(stmt_, index));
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

            std::optional<sqlite3_int64> nullable_integer(int column) const
            {
                if (sqlite3_column_type(stmt_, column) == SQLITE_NULL)
                    return std::nullopt;
                return integer(column);
            }

            counter_t counter(int column = 0) const
            {
                const auto value = integer(column);
                if (value <= 0)
                    throw ConsistencyError("Invalid SQLite counter");
                return static_cast<counter_t>(value);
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

        sqlite3_int64 scalar(sqlite3* db, const char* sql)
        {
            const auto statement = prepare(db, sql);
            Execution query(statement);
            if (!query.next())
                throw DatabaseError("Missing SQLite result");
            return query.integer(0);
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

        bool uses_reception_time(const Record& record)
        {
            return record.time_base() > integer_max ||
                   record.monotonic_ns() > integer_max - record.time_base();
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
                use_reception = uses_reception_time(record);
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

        struct Partition {
            sqlite3_int64 from; // Inclusive start and stable partition ID.
            std::optional<sqlite3_int64> to; // Exclusive. NULL includes INT64_MAX.

            bool operator==(const Partition&) const = default;
        };

        constexpr sqlite3_int64 ns_per_day = 86'400'000'000'000;

        constexpr Partition partition_for(sqlite3_int64 utc_ns)
        {
            const auto start = utc_ns - utc_ns % ns_per_day;
            if (start > integer_max - ns_per_day)
                return {start, std::nullopt};
            return {start, start + ns_per_day};
        }

        fs::path partition_file(Partition partition)
        {
            using namespace std::chrono;
            const year_month_day date{floor<days>(sys_time<nanoseconds>{nanoseconds{partition.from}})};
            char filename[32];
            const auto length = std::snprintf(filename, sizeof(filename), "%04d-%02u-%02u.db",
                                              int(date.year()), unsigned(date.month()), unsigned(date.day()));
            if (length != 13)
                throw std::runtime_error("Invalid SQLite event date");
            return filename;
        }


        // Independent connections never populate or reorder the writer cache.
        Connection open_existing(const fs::path& file)
        {
            const auto path = file.u8string();
            sqlite3* handle{};
            const auto code = sqlite3_open_v2(reinterpret_cast<const char*>(path.c_str()), &handle,
                                              SQLITE_OPEN_READWRITE, nullptr);
            Connection db(handle, sqlite3_close_v2);
            check(handle, code);
            check(handle, sqlite3_busy_timeout(handle, 100));
            return db;
        }

        std::optional<Partition> parse_partition(const fs::path& path)
        {
            using namespace std::chrono;
            const auto name = path.filename().u8string();
            if (name.size() != 13 || name[4] != '-' || name[7] != '-' || !name.ends_with(u8".db"))
                return std::nullopt;
            const auto digits = [&](int start, int length) {
                unsigned value{};
                const auto* first = reinterpret_cast<const char*>(name.data()) + start;
                const auto end = first + length;
                return std::from_chars(first, end, value).ptr == end ? value : 0u;
            };
            const year_month_day date{year(static_cast<int>(digits(0, 4))), month(digits(5, 2)), day(digits(8, 2))};
            if (!date.ok())
                return std::nullopt;
            const auto index = sys_days(date).time_since_epoch().count();
            if (index < 0 || index > integer_max / ns_per_day)
                return std::nullopt;
            return partition_for(index * ns_per_day);
        }

        void bind_range(Execution& row, Uuid id, Partition partition, counter_t low, counter_t high)
        {
            row.uuid(id);
            row.number(2, partition.from);
            row.nullable_integer(3, partition.to);
            row.number(4, low);
            row.number(5, high);
        }

        // A single independent count and additive checksum detect missing
        // rows and altered bounds without opening any partition files at startup.
        std::uint32_t range_crc(Uuid id, Partition partition, counter_t low, counter_t high)
        {
            std::array<std::byte, 48> bytes{};
            write_at(bytes, 0, id.high);
            write_at(bytes, 8, id.low);
            write_at(bytes, 16, static_cast<std::uint64_t>(partition.from));
            write_at(bytes, 24, static_cast<std::uint64_t>(partition.to.value_or(-1)));
            write_at(bytes, 32, low);
            write_at(bytes, 40, high);
            return crc32(bytes);
        }

        bool valid_catalog(sqlite3* db)
        {
            if (scalar(db, "SELECT count(*) FROM pragma_table_info('partition_catalog') WHERE "
                           "(name='storage_id' AND pk=1) OR (name='partition_id' AND pk=2) OR "
                           "name IN ('time_from','time_to','min_counter','max_counter')") != 6 ||
                scalar(db, "SELECT count(*) FROM pragma_table_info('catalog_state') WHERE "
                           "name IN ('id','entries','checksum')") != 3)
                return false;
            try {
                const auto rows = prepare(db, "SELECT storage_id, partition_id, time_from, time_to, "
                                              "min_counter, max_counter FROM partition_catalog");
                Execution row(rows);
                sqlite3_int64 entries{};
                std::uint32_t checksum{};
                while (row.next()) {
                    const Partition partition{row.integer(2), row.nullable_integer(3)};
                    const auto low = row.counter(4);
                    const auto high = row.counter(5);
                    if (row.integer(1) != partition.from || partition.from < 0 ||
                        (partition.to && *partition.to <= partition.from) || low > high)
                        return false;
                    ++entries;
                    checksum += range_crc(row.uuid(), partition, low, high);
                }
                const auto state = prepare(db, "SELECT entries, checksum FROM catalog_state WHERE id=1");
                Execution stored(state);
                return stored.next() && stored.integer(0) == entries && stored.integer(1) == checksum;
            } catch (const ConsistencyError&) {
                return false;
            }
        }

        void reconstruct(sqlite3* db, const fs::path& directory)
        {
            execute(db, "BEGIN IMMEDIATE");
            try {
                execute(db, "DROP TABLE IF EXISTS partition_catalog; DROP TABLE IF EXISTS catalog_state");
                execute(db, catalog_schema);
                const auto insert = prepare(db, "INSERT INTO partition_catalog VALUES(?1, ?2, ?2, ?3, ?4, ?5)");
                sqlite3_int64 entries{};
                std::uint32_t checksum{};
                for (const auto& entry : fs::directory_iterator(directory)) {
                    const auto partition = parse_partition(entry.path());
                    if (!partition)
                        continue;
                    if (!entry.is_regular_file() || !entry.file_size())
                        throw DatabaseError("Invalid SQLite partition file");
                    const auto file = open_existing(entry.path());
                    const auto ranges = prepare(file.get(),
                        "SELECT storage_id, MIN(counter), MAX(counter) FROM events GROUP BY storage_id");
                    Execution range(ranges);
                    while (range.next()) {
                        const auto id = range.uuid();
                        const auto low = range.counter(1);
                        const auto high = range.counter(2);
                        Execution row(insert);
                        bind_range(row, id, *partition, low, high);
                        row.run();
                        ++entries;
                        checksum += range_crc(id, *partition, low, high);
                    }
                }
                const auto state = prepare(db, "INSERT INTO catalog_state VALUES(1, ?, ?)");
                Execution seal(state);
                seal.number(1, entries);
                seal.number(2, checksum);
                seal.run();
                execute(db, "COMMIT");
            } catch (...) {
                sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
                throw;
            }
        }


        struct PartitionConnection {
            Partition partition;
            std::uint64_t last_used;
            Connection db;
            Statement insert;
            Statement bounds{nullptr, sqlite3_finalize};
            Statement extend{nullptr, sqlite3_finalize};
            Statement seal{nullptr, sqlite3_finalize};
            Uuid storage_id{};
            counter_t low{}, high{};
            std::optional<RingSnapshot::iterator> first_reception;
            counter_t last_reception{};

            PartitionConnection(const fs::path& directory, Partition range,
                                std::uint64_t sequence, sqlite3* metadata)
                : partition(range), last_used(sequence),
                  db(open_file(directory / partition_file(range), event_schema)),
                  insert(prepare(db.get(), insert_event))
            {
                const auto attach = prepare(db.get(), "ATTACH DATABASE ? AS routing");
                Execution bind(attach);
                bind.text(1, sqlite3_db_filename(metadata, "main"));
                bind.run();
                execute(db.get(), "PRAGMA routing.synchronous = FULL");
                bounds = prepare(db.get(), "SELECT min_counter, max_counter FROM routing.partition_catalog "
                                          "WHERE storage_id=? AND partition_id=?");
                extend = prepare(db.get(), extend_range);
                seal = prepare(db.get(), "UPDATE routing.catalog_state SET entries=entries+?, "
                                         "checksum=(checksum+?) & 4294967295 WHERE id=1");
            }

            void verify(Uuid id, sqlite3_int64 ring, const Record& record, bool required = true)
            {
                const auto statement = prepare(db.get(),
                    "SELECT record_crc FROM events WHERE storage_id=? AND counter=?");
                Execution query(statement);
                query.uuid(id);
                query.number(2, record.counter());
                if (!query.next()) {
                    if (required)
                        throw ConsistencyError("Missing SQLite identity counter=" + std::to_string(record.counter()));
                    return;
                }
                const auto expected = query.crc();
                if (expected != record.crc())
                    throw ConsistencyError("event identity collision", ring, record.counter(),
                                           expected, record.crc());
            }

            void append(const Statement& lookup, Uuid id, sqlite3_int64 ring, sqlite3_int64 received,
                        const RingSnapshot::iterator& position, const Record& record, const Event& event)
            {
                if (event.use_reception) {
                    // Read through the standalone connection. No pending partition
                    // transaction may hold a lock on shared metadata yet.
                    Execution previous(lookup);
                    previous.uuid(id);
                    previous.number(2, event.counter);
                    if (previous.next()) {
                        const auto expected = previous.crc();
                        if (expected != record.crc())
                            throw ConsistencyError("event identity collision", ring, record.counter(),
                                                   expected, record.crc());
                        verify(id, ring, record, false);
                        return;
                    }
                    if (!first_reception)
                        first_reception = position;
                    last_reception = record.counter();
                }
                if (sqlite3_get_autocommit(db.get())) {
                    execute(db.get(), "BEGIN");
                    storage_id = id;
                }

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
                row.run();
                if (!sqlite3_changes(db.get()))
                    verify(id, ring, record);
                // The validated snapshot is strictly increasing, even with
                // interleaved partitions. A cache miss starts a new interval.
                if (!low)
                    low = record.counter();
                high = record.counter();
            }

            // Only invalid-time diagnostics require an identity claim. Borrow
            // the corresponding snapshot interval until commit, without a
            // per-event key list or early lock on the metadata database.
            void publish_reception()
            {
                const auto claim = prepare(db.get(),
                    "INSERT INTO routing.reception_routed(storage_id, counter, record_crc) "
                    "VALUES (?, ?, ?) ON CONFLICT(storage_id, counter) DO NOTHING");
                for (auto it = *first_reception; ; ++it) {
                    const auto record = *it;
                    if (uses_reception_time(record)) {
                        Execution key(claim);
                        key.uuid(storage_id);
                        key.number(2, record.counter());
                        key.number(3, record.crc());
                        key.run();
                        if (!sqlite3_changes(db.get())) {
                            const auto existing = prepare(db.get(), "SELECT record_crc FROM routing.reception_routed "
                                                                   "WHERE storage_id=? AND counter=?");
                            Execution saved(existing);
                            saved.uuid(storage_id);
                            saved.number(2, record.counter());
                            if (!saved.next())
                                throw DatabaseError("Missing reception routing claim");
                            const auto expected = saved.crc();
                            if (expected != record.crc())
                                throw ConsistencyError("reception identity collision counter=" +
                                    std::to_string(record.counter()) + " expected_crc=" + std::to_string(expected) +
                                    " actual_crc=" + std::to_string(record.crc()));
                        }
                    }
                    if (record.counter() == last_reception)
                        break;
                }
            }

            void publish_range()
            {
                auto minimum = low;
                auto maximum = high;
                std::uint32_t previous_crc{};
                bool added{};
                {
                    Execution previous(bounds);
                    previous.uuid(storage_id);
                    previous.number(2, partition.from);
                    added = !previous.next();
                    if (!added) {
                        const auto before = previous.counter();
                        const auto after = previous.counter(1);
                        previous_crc = range_crc(storage_id, partition, before, after);
                        minimum = std::min(low, before);
                        maximum = std::max(high, after);
                    }
                }
                Execution update(extend);
                bind_range(update, storage_id, partition, low, high);
                update.run();
                if (sqlite3_changes(db.get()) != 1)
                    throw DatabaseError("Partition catalog update failed");

                Execution guard(seal);
                guard.number(1, added);
                guard.number(2, range_crc(storage_id, partition, minimum, maximum) - previous_crc);
                guard.run();
                if (sqlite3_changes(db.get()) != 1)
                    throw DatabaseError("Missing partition catalog state");
            }

            void commit()
            {
                if (sqlite3_get_autocommit(db.get()))
                    return;
                publish_range();
                if (first_reception)
                    publish_reception();
                execute(db.get(), "COMMIT");
                low = high = last_reception = 0;
                first_reception.reset();
            }
        };

    } // namespace


    struct SQLiteDatabase::Impl {
        fs::path directory;
        SQLiteSettings settings;
        Connection metadata;
        Statement read;
        Statement advance;
        Statement lookup;
        sqlite3_int64 catalog_version{-1};
        std::uint64_t sequence{};
        std::list<PartitionConnection> files; // Most recently used first.

        Impl(const fs::path& path, SQLiteSettings options)
            : directory(fs::absolute(path)), settings(options),
              metadata(open_file(directory / "metadata.db", metadata_schema)),
              read(prepare(metadata.get(), "SELECT counter, record_crc FROM checkpoints WHERE storage_id=? AND ring=?")),
              advance(prepare(metadata.get(), advance_checkpoint)),
              lookup(prepare(metadata.get(), "SELECT record_crc FROM reception_routed WHERE storage_id=? AND counter=?"))
        {
            ensure_catalog();
        }

        void rebuild()
        {
            files.clear();
            try {
                reconstruct(metadata.get(), directory);
            } catch (const fs::filesystem_error& error) {
                throw DatabaseError(error.what());
            }
            catalog_version = scalar(metadata.get(), "PRAGMA data_version");
        }

        void ensure_catalog()
        {
            const auto version = scalar(metadata.get(), "PRAGMA data_version");
            if (catalog_version == version)
                return;
            if (valid_catalog(metadata.get()))
                catalog_version = version;
            else
                rebuild();
        }

        PartitionConnection& select(Partition partition)
        {
            if (sequence == std::numeric_limits<std::uint64_t>::max())
                throw std::overflow_error("SQLite event sequence exhausted");
            ++sequence;
            const auto found = std::ranges::find(files, partition, &PartitionConnection::partition);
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
                files.emplace_front(directory, partition, sequence, metadata.get());
            return files.front();
        }
    };


    SQLiteDatabase::SQLiteDatabase(const fs::path& directory, SQLiteSettings settings)
    {
        if (!settings.max_open_databases)
            throw std::invalid_argument("SQLite partition cache capacity must be positive");
        try {
            fs::create_directories(directory);
            impl_ = std::make_unique<Impl>(directory, settings);
        } catch (const fs::filesystem_error& error) {
            throw DatabaseError(error.what());
        }
    }

    SQLiteDatabase::~SQLiteDatabase() = default;


    Checkpoint SQLiteDatabase::checkpoint(Uuid id, std::size_t ring)
    {
        Execution query(impl_->read);
        query.uuid(id);
        query.number(2, checked_key(ring, "ring"));
        return query.next() ? Checkpoint{query.counter(), query.crc(1)} : Checkpoint{};
    }


    void SQLiteDatabase::rebuild_catalog()
    {
        impl_->rebuild();
    }


    std::optional<std::uint32_t> SQLiteDatabase::event_crc(Uuid id, counter_t counter)
    {
        const auto key = checked_key(counter, "counter");
        impl_->ensure_catalog();
        const auto partitions = prepare(impl_->metadata.get(),
            "SELECT time_from, time_to FROM partition_catalog "
            "WHERE storage_id=? AND ? BETWEEN min_counter AND max_counter");
        Execution candidates(partitions);
        candidates.uuid(id);
        candidates.number(2, key);
        std::optional<std::uint32_t> found;
        while (candidates.next()) {
            // Never create a missing candidate or change the writer's LRU.
            const Partition partition{candidates.integer(0), candidates.nullable_integer(1)};
            const auto file = open_existing(impl_->directory / partition_file(partition));
            const auto statement = prepare(file.get(),
                "SELECT record_crc FROM events WHERE storage_id=? AND counter=?");
            Execution query(statement);
            query.uuid(id);
            query.number(2, key);
            if (!query.next())
                continue;
            // Ranges can overlap. A match in one partition does not rule out
            // another persisted copy of the same identity in another partition.
            const auto crc = query.crc();
            if (found && *found != crc)
                throw ConsistencyError("cross-partition event identity collision counter=" + std::to_string(counter) +
                                       " expected_crc=" + std::to_string(*found) +
                                       " actual_crc=" + std::to_string(crc));
            found = crc;
        }
        return found;
    }


    counter_t SQLiteDatabase::maximum_counter(Uuid id)
    {
        impl_->ensure_catalog();
        const auto statement = prepare(impl_->metadata.get(),
            "SELECT MAX(max_counter) FROM partition_catalog WHERE storage_id=? GROUP BY storage_id");
        Execution query(statement);
        query.uuid(id);
        return query.next() ? query.counter() : 0;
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
            for (auto it = snapshot.begin(), end = snapshot.end(); it != end; ++it) {
                const auto record = *it;
                const Event event(record, received);
                const auto partition = partition_for(event.utc_ns);
                impl_->select(partition).append(impl_->lookup, id, index, received, it, record, event);
            }
            for (auto& file : impl_->files)
                file.commit();

            // This single autocommit statement is the final publication step.
            Execution update(impl_->advance);
            update.uuid(id);
            update.number(2, index);
            update.number(3, last);
            const auto crc = snapshot.back().crc();
            update.number(4, crc);
            update.run();
            if (!sqlite3_changes(impl_->metadata.get())) {
                const auto saved = checkpoint(id, ring);
                if (saved.counter == snapshot.cursor().counter && saved.record_crc != crc)
                    throw ConsistencyError("checkpoint CRC mismatch", ring, saved.counter, saved.record_crc, crc);
            }
        } catch (...) {
            // Destroy the transaction ranges and borrowed positions. Closing
            // the connections rolls back all open transactions, including
            // the attached catalog and any failed COMMIT.
            impl_->files.clear();
            throw;
        }
    }

} // namespace logweaver::impl::daemon
