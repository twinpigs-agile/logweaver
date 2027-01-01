// File: src/daemon/sqlitedatabase.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "sqlitedatabase.hpp"
#include "sqlitestatement.hpp"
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

    using namespace sqlite;

    namespace {

        namespace fs = std::filesystem;
        using Connection = std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)>;
        constexpr auto integer_max = std::numeric_limits<sqlite3_int64>::max();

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
                                hostname, process, pid, tid, severity, tag, message, format, blob, record_crc,
                                ingestion_id, utc_offset_minutes)
            VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
            ON CONFLICT (storage_id, counter) DO NOTHING
        )";

        constexpr auto advance_checkpoint = R"(
            INSERT INTO checkpoints (storage_id, ring, counter, record_crc) VALUES (?, ?, ?, ?)
            ON CONFLICT (storage_id, ring) DO UPDATE SET
                counter = excluded.counter, record_crc = excluded.record_crc
            WHERE excluded.counter > checkpoints.counter
        )";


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
            // Reject incompatible files before any persistent journal-mode change.
            const bool initialized = check_schema(handle, false);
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
            if (!initialized)
                check_schema(handle, true);
            return db;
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
              watermark(prepare(db.get(), read_watermark)),
              publish(prepare(db.get(), "UPDATE database_state SET last_ingestion_id=? WHERE id=1 AND last_ingestion_id=?"))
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

        bool append(Uuid id, sqlite3_int64 ring, sqlite3_int64 received, const Record& record, ingestion_id_t ingestion_id)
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
            row.number(18, ingestion_id);
            if (record.utc_offset_minutes() == platform::unknown_offset)
                row.null(19);
            else
                row.number(19, record.utc_offset_minutes());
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

    ingestion_id_t SQLiteDatabase::last_ingestion_id()
    {
        Execution query(impl_->watermark);
        if (!query.next())
            throw DatabaseError("Missing SQLite ingestion watermark");
        const auto value = query.integer(0);
        if (value < 0)
            throw DatabaseError("Invalid SQLite ingestion watermark");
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
        const auto previous = last_ingestion_id();
        auto latest = previous;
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
            if (fresh && latest < integer_max) {
                const auto candidate = latest + 1;
                if (impl_->append(id, index, received, record, candidate)) {
                    latest = candidate;
                    continue;
                }
            }

            // At exhaustion a key from another ring may still be a retry
            // or collision. Resolve it before rejecting a new identity.
            const auto original = current ? current : event_crc(id, counter);
            if (!original && fresh && latest == integer_max)
                throw DatabaseError("SQLite ingestion identifiers exhausted");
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

        if (latest != previous) {
            Execution update(impl_->publish);
            update.number(1, latest);
            update.number(2, previous);
            update.run();
            if (sqlite3_changes(impl_->db.get()) != 1)
                throw DatabaseError("SQLite ingestion watermark update failed");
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
