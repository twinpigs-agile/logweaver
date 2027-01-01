// File: tests/benchmarks/sqlite.cpp
// SPDX-License-Identifier: GPL-3.0-only
// Standalone Release experiment. See docs/sqlite-performance.md.
#include "src/daemon/sqlitedatabase.hpp"
#include "src/daemon/sqliteretention.hpp"
#include "src/daemon/sqlitestatement.hpp"
#include "src/query/sqliteexecutor.hpp"
#include "src/query/sqlitefunctions.hpp"
#include "src/query/sqlitegenerator.hpp"
#include "src/query/sqlitelayout.hpp"
#include "src/query/text.hpp"
#include "tests/daemon/sql.hpp"
#include "tests/ringbuffer/storage_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <numeric>
#include <random>
#include <source_location>

namespace logweaver::impl::query
{
    struct SQLiteReaderTestAccess {
        static sqlite3 *db(SQLiteQueryExecutor &e)
        {
            return e.db_.get();
        }
        static void chunk(SQLiteQueryExecutor &e, size_t n)
        {
            e.limits_.max_identifiers = n;
        }
    };
} // namespace logweaver::impl::query

namespace
{
    using namespace logweaver::impl;
    using namespace logweaver::impl::query;
    using namespace std;
    namespace sql = daemon::sqlite;
    using Timer = chrono::steady_clock;
    constexpr int64_t start_day = 1796083200000000000LL;
    constexpr int64_t day = 86400000000000LL;
    constexpr Timestamp now{start_day + day};
    double us(Timer::time_point start)
    {
        return chrono::duration<double, micro>(Timer::now() - start).count();
    }
    void require(bool ok, source_location loc = source_location::current())
    {
        if (!ok)
            throw runtime_error("unexpected benchmark result at " + to_string(loc.line()));
    }

    constexpr const char *programs[] = {
        "time >= @1970-01-01T00:00Z",
        "time >= $NOW - 1h",
        "@2026-12-01T10:00 <= time AND time < @2026-12-01T10:05",
        "time >= $NOW - 24h AND severity >= @error",
        "time >= $NOW - 24h AND severity = @warning",
        "time >= $NOW - 24h AND severity IN (@error,@critical,@fatal)",
        "time >= $NOW - 24h AND hostname = 'server01'",
        "time >= $NOW - 24h AND hostname = 'server01' AND pid = 1234",
        "time >= $NOW - 24h AND message CONTAINS 'timeout' NOCASE",
        "time >= $NOW - 7d AND @09:00 <= local_time < @18:00",
        "time >= $NOW - 7d AND @09:00 <= time < @18:00",
        "LET $errors = { severity >= @error }; time >= $NOW - 24h AND (hostname,pid) IN $errors.(hostname,pid)",
        "LET $errors = { severity >= @error ORDER BY time DESC LIMIT 100 }; time >= $NOW - 24h AND pid IN "
        "$errors.pid",
        "time >= $NOW - 12h",
        "time >= $NOW - 24h AND severity = @critical",
        "time >= $NOW"};

    // Readers and writer start against the unmodified schema. Only the disposable
    // empty events table changes. SQLite reprepares statements after DDL.
    void configure(daemon::Sql &db, string name)
    {
        if (name == "native")
            return;
        require(db.integer("PRAGMA user_version") == 4);
        if (name == "A")
            return;
        if (name == "B") {
            db.exec("CREATE INDEX events_cover ON events(ingestion_id,utc_ns)");
            return;
        }
        if (name == "C") {
            db.exec("CREATE INDEX events_cover ON events(ingestion_id,utc_ns,severity)");
            return;
        }
        auto ddl = db.scalar("SELECT sql FROM sqlite_schema WHERE name='events'");
        ddl.resize(ddl.find("ingestion_id INTEGER"));
        ddl += "ingestion_id INTEGER PRIMARY KEY NOT NULL CHECK (ingestion_id >= 1), UNIQUE(storage_id,counter)) "
               "STRICT";
        db.exec("DROP TABLE events");
        db.exec(ddl.c_str());
        if (name == "F1")
            db.exec("CREATE INDEX events_utc_ns ON events(utc_ns,ingestion_id)");
        else if (name == "F2")
            db.exec("CREATE INDEX events_utc_ns ON events(utc_ns,severity,ingestion_id)");
        else
            db.exec("CREATE INDEX events_utc_ns ON events(utc_ns)");
        if (name == "E")
            db.exec("CREATE INDEX events_cover ON events(ingestion_id,utc_ns,severity)");
        else if (name == "G")
            db.exec("CREATE INDEX events_severity ON events(severity,ingestion_id,utc_ns)");
        else if (name == "H")
            db.exec("CREATE INDEX events_host ON events(hostname,pid,ingestion_id)");
        else
            require(name == "D" || name == "F1" || name == "F2");
    }

    void populate(daemon::SQLiteDatabase &db, int rows, string mode, int batch, const filesystem::path &file)
    {
        mt19937 rng(43);
        constexpr array<uint64_t, 1> sizes{4 * 1024 * 1024};
        vector<byte> memory(*RingBuffers::required_size(sizes)), copy(sizes[0]), blob(65536, byte{42});
        RingBuffers rings{memory};
        vector<double> times;
        int attachments = 0;
        uintmax_t wal = 0;
        array<counter_t, 8> counters{};
        bool small = mode == "small";
        for (int base = 0; base < rows; base += batch) {
            auto src = small ? 0 : base / batch % 8;
            Uuid id{43, static_cast<uint64_t>(src + 1)};
            auto seed = rng;
            auto make = [&](bool conflict) {
                rng = seed;
                require(rings.initialize(sizes, fixture::metadata) == RingError::none);
                fixture::counter(memory, counters[src]);
                for (int i = base; i < base + batch; ++i) {
                    auto roll = rng() % 10000;
                    int level = small         ? int(roll % 8)
                                : roll < 4    ? 7
                                : roll < 8    ? 6
                                : roll < 18   ? 5
                                : roll < 100  ? 4
                                : roll < 1100 ? 3
                                : roll < 8500 ? 2
                                : roll < 9700 ? 1
                                              : 0;
                    int lengths[] = {48, 256, 1024};
                    string message =
                        conflict ? "collision" : (rng() % 100 == 0 ? "Timeout " : "request ") + to_string(i);
                    message.resize(small ? 48 : lengths[rng() % 3], 'x');
                    auto host = "server0" + to_string(src + 1);
                    auto process = "app" + to_string(rng() % 6);
                    bool binary = mode == "blob" && i % 100 == 0;
                    // Four identical timestamps per group, plus delays up to six hours.
                    int64_t stamp = start_day + day / rows * (i / 4 * 4);
                    if (!small && rng() % 5 == 0)
                        stamp -= int64_t(rng() % 21600) * 1000000000;
                    LogEntry entry{.severity = static_cast<Severity>(level),
                                   .time_base = static_cast<uint64_t>(stamp),
                                   .pid = 1234 + rng() % 16,
                                   .tid = rng() % 128,
                                   .hostname = host,
                                   .process = process,
                                   .tag = i % 3 ? "http" : "db",
                                   .message = message,
                                   .format = binary ? "raw" : "",
                                   .blob = binary ? Blob{blob} : Blob{},
                                   .utc_offset_minutes = static_cast<int16_t>(src * 60 - 180)};
                    require(bool(rings.write(0, entry)));
                    if (binary && !conflict)
                        ++attachments;
                }
                auto result = rings.buffer(0)->snapshot_after({}, copy);
                require(result && result.snapshot.validate() == RingError::none &&
                        result.snapshot.size() == size_t(batch));
                return result.snapshot;
            };
            auto snapshot = make(false);
            auto t = Timer::now();
            require(!db.store(id, 0, snapshot).collisions);
            times.push_back(us(t));
            wal = max(wal, filesystem::file_size(file.string() + "-wal"));
            if (base + batch == rows) {
                for (bool conflict : {false, true}) {
                    if (conflict)
                        snapshot = make(true);
                    auto begin = Timer::now();
                    for (int i = 0; i < 10; ++i)
                        require(db.store(id, 0, snapshot).collisions == size_t(conflict ? batch : 0));
                    cout << "retry " << conflict << " " << us(begin) / 10 << endl;
                }
            }
            counters[src] += batch;
        }
        sort(times.begin(), times.end());
        auto sum = accumulate(times.begin(), times.end(), 0.);
        cout << "write " << rows * 1e6 / sum << " " << sum / times.size();
        for (int p : {50, 95, 99})
            cout << " " << times[(times.size() - 1) * p / 100];
        cout << " " << wal << " " << attachments << endl;
    }

    struct Stats {
        int statements{};
        int64_t vm{}, sorts{};
    };
    int profile(unsigned, void *data, void *stmt, void *)
    {
        auto &stats = *static_cast<Stats *>(data);
        ++stats.statements;
        stats.vm += sqlite3_stmt_status(static_cast<sqlite3_stmt *>(stmt), SQLITE_STMTSTATUS_VM_STEP, 1);
        stats.sorts += sqlite3_stmt_status(static_cast<sqlite3_stmt *>(stmt), SQLITE_STMTSTATUS_SORT, 1);
        return 0;
    }

    void select_rows(SQLiteQueryExecutor &reader, string label, const AnalyzedProgram &plan, QueryRequest request,
                     size_t chunk)
    {
        SQLiteReaderTestAccess::chunk(reader, chunk);
        auto db = SQLiteReaderTestAccess::db(reader);
        Stats stats;
        sqlite3_trace_v2(db, SQLITE_TRACE_PROFILE, profile, &stats);
        size_t count = 0, peak = 0;
        double first = 0, page = 0;
        auto t = Timer::now();
        for (;;) {
            auto c = reader.execute(plan, request);
            if (!first)
                first = us(t);
            if (!page && c.status != PageStatus::more_in_page)
                page = us(t);
            count += c.ingestion_ids.size();
            peak = max(peak, c.ingestion_ids.capacity() * sizeof(IngestionId));
            if (!c.next)
                break;
            request = *c.next;
        }
        auto total = us(t);
        sqlite3_trace_v2(db, 0, nullptr, nullptr);
        cout << "query " << label << " " << chunk << " " << count << " " << first << " " << page << " " << total
             << " " << 1e6 * count / total << " " << stats.statements << " " << stats.vm << " " << stats.sorts
             << " " << peak << endl;
    }

    void explain(sqlite3 *db, string label, const string &statement)
    {
        auto stmt = sql::prepare(db, ("EXPLAIN QUERY PLAN " + statement).c_str());
        sql::Execution rows(stmt);
        while (rows.next())
            cout << "plan " << label << " " << rows.string(3) << "\n";
    }

    void query_matrix(SQLiteQueryExecutor &reader, daemon::Sql &control, int rows, QueryOrigin empty)
    {
        auto db = SQLiteReaderTestAccess::db(reader);
        auto broad = analyze_text(programs[0]);
        auto origin = reader.execute(broad, InitialRequest{1}).start.origin;
        for (string phase : {"fresh", "analyzed", "optimized"}) {
            if (phase == "analyzed") {
                control.exec("ANALYZE");
            }
            if (phase == "optimized") {
                control.exec("PRAGMA optimize");
            }
            int index = 0;
            for (auto text : programs) {
                auto plan = analyze_text(text);
                auto label = phase + "-Q" + to_string(++index);
                auto generated = SQLiteGenerator{}.generate(
                    plan, QueryContext{now}, DeliveryContext{HistoricalPage{rows, {}, Direction::ascending}, 1001});
                explain(db, label, generated.sql);
                if (phase == "fresh")
                    cout << "sql " << label << " " << generated.sql << endl;
                if (phase == "optimized" || (rows > 100000 && index > 6))
                    continue;
                select_rows(reader, label, plan, InitialRequest{50000}, index >= 12 && index <= 13 ? 50000 : 1000);
            }
        }
        explain(db, "get", layout::event_lookup(50));
        explain(db, "retention", daemon::retention::select_keys);
        for (int chunk : {100, 1000, 10000, 50000}) {
            for (auto page : {500u, 50000u}) {
                if (rows > 100000 && (chunk < 10000 || page == 500))
                    continue;
                for (auto dir : {Direction::ascending, Direction::descending}) {
#ifdef W42
                    // Avoid quadratic rescans on the old descending plan.
                    if (dir == Direction::descending && rows > 10000 && (page < 50000 || chunk < rows / 10))
                        continue;
#endif
                    select_rows(reader, string(dir == Direction::ascending ? "asc" : "desc") + to_string(page),
                                broad, InitialRequest{page, dir}, chunk);
                }
            }
        }
        for (int repeat = 0; repeat < (rows > 100000 ? 1 : 3); ++repeat)
            select_rows(reader, "steady", broad, InitialRequest{50000}, 1000);
        for (int gap : {100, rows / 2}) {
            select_rows(reader, "increment" + to_string(gap), broad, IncrementRequest{empty, 50000, rows - gap},
                        1000);
        }
        SQLiteReaderTestAccess::chunk(reader, 1000);
        auto nav = analyze_navigation(programs[0], "severity >= @error");
        for (int pos : {100, rows / 2, rows - 100})
            for (auto dir : {Direction::ascending, Direction::descending}) {
                HistoryRequest seek{origin, 100, pos, dir};
                auto begin = Timer::now();
                auto page = reader.execute(broad, seek);
                cout << "seek " << pos << " " << (dir == Direction::ascending) << " " << us(begin)
                     << " " << page.ingestion_ids.size() << endl;
                HistoryRequest req{origin, 1, pos, dir};
                auto t = Timer::now();
                auto result = reader.execute(nav, req);
                cout << "nav " << pos << " " << (dir == Direction::ascending) << " " << us(t) << " "
                     << result.first_id().value_or(0) << endl;
            }
        auto generated = SQLiteGenerator{}.generate(
            broad, QueryContext{now}, DeliveryContext{HistoricalPage{rows, {}, Direction::ascending}, 101});
        auto t = Timer::now();
        for (int i = 0; i < 500; ++i)
            sql::prepare(db, generated.sql.c_str());
        auto prep = us(t) / 500;
        t = Timer::now();
        for (int i = 0; i < 500; ++i)
            (void)reader.execute(broad, InitialRequest{100});
        cout << "prepare " << prep << " " << us(t) / 500 << endl;
    }

    void retrieval(SQLiteQueryExecutor &reader, int rows)
    {
        mt19937 rng(42);
        auto db = SQLiteReaderTestAccess::db(reader);
        for (int n : {1, 10, 50, 100, 500, 1000})
            for (string mode : {"adjacent", "sparse", "random", "repeat", "missing", "binary"}) {
                vector<int64_t> ids;
                for (int i = 0; i < n; ++i) {
                    int id = mode == "adjacent"  ? i
                             : mode == "repeat"  ? i % 5
                             : mode == "missing" ? rows + i
                             : mode == "binary"  ? (i * 100) % rows
                                                 : i * (rows / n);
                    ids.push_back(id + 1);
                }
                if (mode == "random")
                    shuffle(ids.begin(), ids.end(), rng);
                auto sample = reader.get_events(ids);
                require(sample.results.size() == ids.size());
                auto t = Timer::now();
                for (int i = 0; i < 10; ++i)
                    (void)reader.get_events(ids);
                cout << "get " << n << " " << mode << " " << us(t) / 10 << " " << sample.bytes << endl;
            }
        for (int width : {16, 32, 64, 128, 256}) {
            if (width > sqlite3_limit(db, SQLITE_LIMIT_VARIABLE_NUMBER, -1))
                continue;
            auto t = Timer::now();
            for (int rep = 0; rep < 10; ++rep) {
                sql::Transaction transaction(db, "BEGIN");
                sql::Statement stmt{nullptr, sqlite3_finalize};
                for (int base = 0; base < 1000; base += width) {
                    int length = min(width, 1000 - base);
                    if (!stmt || length != width)
                        stmt = sql::prepare(db, layout::event_lookup(length).c_str());
                    sql::Execution group(stmt);
                    for (int j = 0; j < length; ++j)
                        group.number(j + 1, 1 + (base + j) * (rows / 1000));
                    int count = 0;
                    while (group.next())
                        ++count;
                    require(count == length);
                }
                transaction.commit();
            }
            cout << "group " << width << " " << us(t) / 10 << endl;
        }
    }

    // Same statements and transaction boundary as maintain(), with fixed cutoffs.
    void retain(sqlite3 *db, int64_t cutoff)
    {
        auto keys = sql::prepare(db, daemon::retention::select_keys);
        auto del = sql::prepare(db, daemon::retention::delete_event);
#ifdef W42
        vector<sql::EventKey> batch(5000);
#else
        vector<int64_t> batch(5000);
#endif
        size_t removed = 0, count;
        auto t = Timer::now();
        do {
            sql::Transaction tx(db, "BEGIN DEFERRED");
            count = 0;
            {
                sql::Execution query(keys);
                query.number(1, cutoff);
                query.number(2, batch.size());
                while (count < batch.size() && query.next()) {
#ifdef W42
                    query.read_key(batch[count++]);
#else
                    batch[count++] = query.integer(0);
#endif
                }
            }
            for (size_t i = 0; i < count; ++i) {
                sql::Execution row(del);

#ifdef W42
                row.blob(1, batch[i].storage_id);
                row.number(2, batch[i].counter);
#else
                row.number(1, batch[i]);
#endif
                row.run();
                require(sqlite3_changes(db) == 1);
            }
            tx.commit();
            removed += count;
        } while (count == batch.size());
        cout << "remove " << removed << " " << us(t) << endl;
    }

    void run(filesystem::path dir, string name, int rows, string mode, int batch)
    {
        require((mode == "small" || mode == "mixed" || mode == "blob") && rows >= 10000 && batch > 0 &&
                batch <= 1000 && rows % batch == 0 && filesystem::create_directory(dir));
        auto file = dir / "logweaver.db";
        cout << "run " << name << " " << rows << " " << mode << " " << batch << " " << sqlite3_libversion() << endl;
        daemon::SQLiteDatabase writer(dir);
        SQLiteQueryExecutor reader(file, ChunkLimits{1000, 4 * 1024 * 1024}, [] { return now; });
        daemon::Sql db(file);
        configure(db, name);
        auto empty = reader.execute(analyze_text(programs[0]), InitialRequest{1}).start.origin;
        sqlite3 *handle{};
        sql::check(nullptr, sqlite3_open_v2(file.c_str(), &handle, SQLITE_OPEN_READWRITE, nullptr));
        unique_ptr<sqlite3, decltype(&sqlite3_close)> control(handle, sqlite3_close);
        sql::execute(handle, "PRAGMA synchronous=FULL");
        cout << "config " << db.integer("PRAGMA page_size") << " " << db.scalar("PRAGMA journal_mode") << " "
             << db.integer("PRAGMA cache_size") << " " << db.integer("PRAGMA wal_autocheckpoint") << " "
             << db.scalar("SELECT group_concat(compile_options) FROM pragma_compile_options") << endl;
        populate(writer, rows, mode, batch, file);
        require(db.integer("SELECT count(*) FROM events") == rows);
        db.exec("PRAGMA wal_checkpoint(TRUNCATE)");
        cout << "bytes " << filesystem::file_size(file) << endl;
        if (sqlite3_compileoption_used("ENABLE_DBSTAT_VTAB")) {
            auto stmt = sql::prepare(
                handle,
                R"(SELECT name,sum(pgsize),max(length(path)-length(replace(path,'/',''))),100.0*(sum(pgsize)-sum(unused))/sum(pgsize) FROM dbstat WHERE pagetype!='overflow' GROUP BY name)");
            sql::Execution usage(stmt);
            while (usage.next())
                cout << "tree " << usage.string(0) << " " << usage.integer(1) << " " << usage.integer(2) << " "
                     << sqlite3_column_double(stmt.get(), 3) << endl;
            cout << "total "
                 << db.scalar("SELECT group_concat(name||'='||bytes) FROM (SELECT name,sum(pgsize) bytes FROM "
                              "dbstat GROUP BY name)")
                 << endl;
        }
        query_matrix(reader, db, rows, empty);
        retrieval(reader, rows);
        retain(handle, start_day + day / 2);
        select_rows(reader, "sparse", analyze_text(programs[0]), InitialRequest{50000}, 1000);
        retain(handle, start_day + day);
        require(db.integer("SELECT count(*) FROM events") == 0);
    }
} // namespace

int main(int argc, char **argv)
{
    if (argc != 6)
        return 2;
    try {
        run(argv[1], argv[2], stoi(argv[3]), argv[4], stoi(argv[5]));
    } catch (const exception &e) {
        cerr << e.what() << endl;
        return 1;
    }
}
