// File: src/query/sqliteexecutor.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "sqliteexecutor.hpp"
#include "sqlitefunctions.hpp"
#include "sqlitegenerator.hpp"
#include "sqlitelayout.hpp"
#include "../daemon/sqlitestatement.hpp"

#include <algorithm>
#include <chrono>
#include <limits>
#include <unordered_map>


namespace logweaver::impl::query {

    namespace {

        using Error = ExecutionErrorCode;
        using daemon::sqlite::Statement;
        using layout::slot;
        constexpr auto max_id = std::numeric_limits<std::int64_t>::max();

        [[noreturn]] void fail(Error error, int rc, const char* detail)
        {
            switch (rc & 0xff) {
            case SQLITE_BUSY: case SQLITE_LOCKED: error = Error::contention; break;
            case SQLITE_NOMEM: case SQLITE_TOOBIG: error = Error::resource; break;
            case SQLITE_CANTOPEN: case SQLITE_IOERR: error = Error::unavailable; break;
            case SQLITE_NOTADB: case SQLITE_CORRUPT: error = Error::incompatible_schema; break;
            }
            throw ExecutionError(error, "SQLite " + std::to_string(rc) + ": " + detail);
        }

        void check(sqlite3* db, int rc, Error error)
        {
            if (rc != SQLITE_OK)
                fail(error, rc, db ? sqlite3_errmsg(db) : sqlite3_errstr(rc));
        }

        template<class Action>
        auto guarded(Action action, Error error)
        {
            try {
                return action();
            } catch (const GenerationError& ex) {
                if (ex.code == GenerationErrorCode::invalid_delivery)
                    throw ExecutionError(Error::invalid_continuation, ex.what(), ex.code, ex.span);
                throw ExecutionError(Error::generation, ex.what(), ex.code, ex.span);
            } catch (const daemon::sqlite::SQLiteError& ex) {
                fail(error, ex.code, ex.what());
            } catch (const daemon::DatabaseError& ex) {
                throw ExecutionError(error, ex.what());
            } catch (const daemon::ConsistencyError& ex) {
                throw ExecutionError(Error::representation, ex.what());
            } catch (const std::bad_alloc&) {
                throw ExecutionError(Error::resource, "Allocation failed");
            } catch (const std::length_error&) {
                throw ExecutionError(Error::resource, "Result exceeds container capacity");
            }
        }

        auto read(sqlite3* db, auto action)
        {
            return guarded([&] {
                daemon::sqlite::Transaction transaction(db, "BEGIN");
                // The action owns every statement, including any lookahead row.
                auto result = action();
                transaction.commit();
                return result;
            }, Error::transaction);
        }

        Statement prepare(sqlite3* db, const char* sql)
        {
            sqlite3_stmt* raw{};
            check(db, sqlite3_prepare_v2(db, sql, -1, &raw, nullptr), Error::preparation);
            return Statement(raw, sqlite3_finalize);
        }

        bool step(sqlite3_stmt* stmt)
        {
            const auto rc = sqlite3_step(stmt);
            if (rc == SQLITE_DONE)
                return false;
            if (rc != SQLITE_ROW)
                fail(Error::evaluation, rc, sqlite3_errmsg(sqlite3_db_handle(stmt)));
            return true;
        }

        void require(bool valid, const char* detail)
        {
            if (!valid)
                throw ExecutionError(Error::representation, detail);
        }

        std::int64_t integer(sqlite3_stmt* row, int index)
        {
            require(sqlite3_column_type(row, index) == SQLITE_INTEGER, "Expected an integer");
            return sqlite3_column_int64(row, index);
        }

        DatabaseState state(sqlite3* db)
        {
            return daemon::sqlite::read_state(prepare(db, daemon::sqlite::select_state));
        }

        Timestamp now()
        {
            using namespace std::chrono;
            return {duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count()};
        }

        Continuation resolve(sqlite3* db, Uuid id, const QueryRequest& request, const SQLiteQueryExecutor::Clock& clock)
        {
            return std::visit([&]<class T>(const T& r) -> Continuation {
                if constexpr (!std::is_same_v<T, InitialRequest>) {
                    if (r.origin.database_id != id)
                        throw ExecutionError(Error::database_mismatch, "Query origin belongs to another database");
                }
                if (!r.page_size)
                    throw ExecutionError(Error::invalid_request, "Page size must be positive");
                if constexpr (std::is_same_v<T, InitialRequest>) {
                    const auto [database_id, h] = state(db);
                    return {{QueryContext{clock ? clock() : now(), r.utc_offset_minutes}, h, database_id, r.parameters},
                            r.page_size, r.page_size,
                            HistoricalPage{h, {}, r.direction}};
                } else if constexpr (std::is_same_v<T, HistoryRequest>) {
                    return {r.origin, r.page_size, r.page_size,
                            HistoricalPage{r.origin.history, r.position, r.direction}};
                } else if constexpr (std::is_same_v<T, IncrementRequest>) {
                    return {r.origin, r.page_size, r.page_size, IncrementalPage{r.acknowledged, state(db).last_ingestion_id}};
                } else {
                    return r;
                }
            }, request);
        }

        DeliveryContext delivery(const Continuation& start, ChunkLimits limits)
        {
            const auto h = start.origin.history;
            const auto* history = std::get_if<HistoricalPage>(&start.page);
            if (h < 0 || !start.remaining || start.remaining > start.page_size ||
                (history ? history->watermark != h : std::get<IncrementalPage>(start.page).acknowledged < h))
                throw ExecutionError(Error::invalid_continuation, "Inconsistent page context");

            // W2 checks P, direction and L <= C <= U. Keep room for one
            // lookahead even when both caller limits exceed SQLite INTEGER.
            const auto count = std::min<std::uint64_t>({start.remaining, limits.max_entries, max_id - 1});
            return {start.page, count + 1, start.origin.parameters};
        }

        std::size_t event_bytes(sqlite3_stmt* row)
        {
            std::size_t result = sizeof(RetrievedEvent);
            for (const auto field : {Field::hostname, Field::process, Field::tag, Field::message, Field::format}) {
                const auto index = slot(field);
                require(sqlite3_column_type(row, index) == SQLITE_TEXT, "Expected event text");
                const auto bytes = static_cast<std::size_t>(sqlite3_column_bytes(row, index));
                if (bytes > std::numeric_limits<std::size_t>::max() - result)
                    throw ExecutionError(Error::resource, "Event size overflow");
                result += bytes;
            }
            return result;
        }

        RetrievedEvent decode(sqlite3_stmt* row)
        {
            require(sqlite3_column_count(row) == layout::count, "Unexpected event layout");
            const auto number = [&](Field field) { return integer(row, slot(field)); };
            const auto text = [&](Field field) {
                const auto index = slot(field);
                require(sqlite3_column_type(row, index) == SQLITE_TEXT, "Expected event text");
                const auto* bytes = reinterpret_cast<const char*>(sqlite3_column_text(row, index));
                if (!bytes)
                    throw ExecutionError(Error::resource, "Cannot read event text");
                return std::string(bytes, static_cast<std::size_t>(sqlite3_column_bytes(row, index)));
            };
            std::optional<std::int16_t> offset;
            if (sqlite3_column_type(row, slot(Field::utc_offset)) != SQLITE_NULL) {
                const auto minutes = number(Field::utc_offset);
                require(valid_utc_offset(minutes), "Invalid source UTC offset");
                offset = static_cast<std::int16_t>(minutes);
            }
            const auto id = integer(row, layout::ingestion);
            const auto crc = number(Field::record_crc);
            const auto severity = number(Field::severity);
            const auto size = number(Field::blob);
            require(id > 0 && number(Field::counter) > 0 && size >= 0 &&
                    std::in_range<std::uint32_t>(crc) && severity >= 0 &&
                    severity < static_cast<std::int64_t>(severity_count), "Invalid event metadata");
            constexpr int key = slot(Field::storage_id);
            require(sqlite3_column_type(row, key) == SQLITE_BLOB && sqlite3_column_bytes(row, key) == 16,
                    "Invalid storage UUID");
            const auto* uuid = static_cast<const unsigned char*>(sqlite3_column_blob(row, key));
            if (!uuid)
                throw ExecutionError(Error::resource, "Cannot read storage UUID");
            const auto storage = daemon::sqlite::decode_uuid(uuid);
            return {id, storage, number(Field::counter), static_cast<std::uint32_t>(crc), number(Field::ring),
                    Timestamp{number(Field::received_ns)}, Timestamp{number(Field::time_base)},
                    Duration{number(Field::monotonic_ns)}, Timestamp{number(Field::time)},
                    text(Field::hostname), text(Field::process), number(Field::pid), number(Field::tid),
                    static_cast<Severity>(severity), text(Field::tag), text(Field::message),
                    {text(Field::format), static_cast<std::uint64_t>(size)}, offset};
        }

        void resume(QueryChunk& chunk)
        {
            auto& next = chunk.next.emplace(chunk.start);
            next.remaining -= chunk.entries.size();
            if (next.remaining) {
                chunk.status = PageStatus::more_in_page;
            } else {
                chunk.status = PageStatus::more_pages;
                next.remaining = next.page_size;
            }
            if (auto* history = std::get_if<HistoricalPage>(&next.page))
                history->position = chunk.last_id();
            else
                std::get<IncrementalPage>(next.page).continuation = chunk.last_id();
        }

        QueryChunk retrieve(sqlite3* db, Uuid database_id, const auto& input, const QueryRequest& request,
                            const SQLiteQueryExecutor::Clock& clock, ChunkLimits limits)
        {
            return read(db, [&] {
                QueryChunk chunk{resolve(db, database_id, request, clock)};
                const auto page = delivery(chunk.start, limits);
                const auto query = SQLiteGenerator{}.generate(input, chunk.start.origin.clock, page);
                const auto stmt = prepare(db, query.sql.c_str());
                int index = 1;
                for (const auto& value : query.parameters)
                    check(db, bind_sqlite_value(stmt.get(), index++, value), Error::binding);

                require(sqlite3_column_count(stmt.get()) == 2, "Expected event index selection");
                while (step(stmt.get())) {
                    if (chunk.entries.size() == page.limit - 1) {
                        resume(chunk);
                        break;
                    }
                    const auto id = integer(stmt.get(), 0);
                    require(id > 0, "Invalid ingestion ID");
                    // RPC caps native chunks at 1 Mi entries. Avoid vector growth
                    // beyond that reservation, without preallocating arbitrary limits.
                    if (chunk.entries.empty() && page.limit - 1 <= 1024 * 1024)
                        chunk.entries.reserve(page.limit - 1);
                    chunk.entries.push_back({id, Timestamp{integer(stmt.get(), 1)}});
                }
                return chunk;
            });
        }

        Statement lookup(sqlite3* db, std::int64_t id, const char* sql)
        {
            if (id <= 0)
                throw ExecutionError(Error::invalid_request, "Expected a positive ingestion ID");
            auto stmt = prepare(db, sql);
            check(db, sqlite3_bind_int64(stmt.get(), 1, id), Error::binding);
            return stmt;
        }

        void find(sqlite3_stmt* stmt)
        {
            if (!step(stmt))
                throw ExecutionError(Error::not_found, "Event not found");
        }

    } // namespace


    SQLiteQueryExecutor::SQLiteQueryExecutor(const std::filesystem::path& file, ChunkLimits limits, Clock clock)
        : db_(nullptr, sqlite3_close_v2), limits_(limits), clock_(std::move(clock))
    {
        if (!limits.max_entries || !limits.max_event_ids || !limits.max_event_bytes || !limits.max_attachment_bytes)
            throw ExecutionError(Error::invalid_limits, "Chunk limits must be positive");

        guarded([&] {
            const auto name = file.u8string();
            sqlite3* db{};
            const auto rc = sqlite3_open_v2(reinterpret_cast<const char*>(name.c_str()), &db,
                                            SQLITE_OPEN_READONLY, nullptr);
            db_.reset(db);
            check(db, rc, Error::unavailable);
            if (!daemon::sqlite::check_schema(db, false, &database_id_))
                throw ExecutionError(Error::incompatible_schema, "Uninitialized database");
            check(db, register_sqlite_functions(db), Error::preparation);
        }, Error::incompatible_schema);
    }

    SQLiteQueryExecutor::~SQLiteQueryExecutor() = default;

    void SQLiteQueryExecutor::cancellation(CancelCheck check, void* context) noexcept
    {
        cancelled_ = check;
        cancellation_context_ = context;
        if (!check) {
            sqlite3_progress_handler(db_.get(), 0, nullptr, nullptr);
            return;
        }
        sqlite3_progress_handler(db_.get(), 1000, [](void* ptr) -> int {
            const auto& self = *static_cast<SQLiteQueryExecutor*>(ptr);
            return self.cancelled_(self.cancellation_context_);
        }, this);
    }

    bool SQLiteQueryExecutor::idle() const noexcept
    {
        return sqlite3_get_autocommit(db_.get()) && !sqlite3_next_stmt(db_.get(), nullptr);
    }

    DatabaseState SQLiteQueryExecutor::database_state()
    {
        return read(db_.get(), [&] { return state(db_.get()); });
    }

    QueryChunk SQLiteQueryExecutor::execute(const AnalyzedProgram& program, const QueryRequest& request)
    {
        return retrieve(db_.get(), database_id_, program, request, clock_, limits_);
    }

    QueryChunk SQLiteQueryExecutor::execute(const AnalyzedSearch& search, const QueryRequest& request)
    {
        return retrieve(db_.get(), database_id_, search, request, clock_, limits_);
    }

    EventBatch SQLiteQueryExecutor::get_events(std::span<const IngestionId> ids)
    {
        return bounded_events(ids, std::numeric_limits<std::size_t>::max());
    }

    EventBatch SQLiteQueryExecutor::bounded_events(std::span<const IngestionId> ids, std::size_t single_bytes)
    {
        if (ids.empty())
            return {};
        if (ids.size() > limits_.max_event_ids)
            throw ExecutionError(Error::request_limit, "Too many event positions. Request fewer identifiers");
        for (const auto id : ids)
            if (id <= 0)
                throw ExecutionError(Error::invalid_request, "Expected a positive ingestion ID");

        auto* db = db_.get();
        return read(db, [&] {
            const int variables = sqlite3_limit(db, SQLITE_LIMIT_VARIABLE_NUMBER, -1);
            if (variables < 1)
                throw ExecutionError(Error::preparation, "SQLite cannot bind an event identifier");
            const auto group = std::min<std::size_t>(64, variables);

            EventBatch batch;
            batch.results.reserve(ids.size());
            std::unordered_map<IngestionId, std::size_t> first;
            std::vector<std::size_t> positions;
            for (const auto id : ids) {
                const auto index = batch.results.size();
                if (first.emplace(id, index).second)
                    positions.push_back(index);
                batch.results.push_back({id, {}});
            }

            // Reuse the full group statement. A shorter tail has its own shape.
            Statement stmt{nullptr, sqlite3_finalize};
            std::size_t width{};
            for (std::size_t base = 0; base < positions.size(); base += width) {
                const auto count = std::min(group, positions.size() - base);
                if (count != width) {
                    width = count;
                    stmt = prepare(db, layout::event_lookup(width).c_str());
                } else {
                    check(db, sqlite3_reset(stmt.get()), Error::preparation);
                }
                for (std::size_t i = 0; i < width; ++i)
                    check(db, sqlite3_bind_int64(stmt.get(), static_cast<int>(i + 1),
                                               ids[positions[base + i]]), Error::binding);

                // Place rows by ordinal. No SQL sort of the message payload is needed.
                std::size_t rows{};
                while (step(stmt.get())) {
                    ++rows;
                    const auto ordinal = integer(stmt.get(), layout::position);
                    require(ordinal >= 0 && static_cast<std::size_t>(ordinal) < width, "Invalid event position");
                    auto& result = batch.results[positions[base + static_cast<std::size_t>(ordinal)]];
                    if (sqlite3_column_type(stmt.get(), layout::ingestion) == SQLITE_NULL)
                        continue;
                    require(integer(stmt.get(), layout::ingestion) == result.ingestion_id, "Unexpected event ID");
                    const auto bytes = event_bytes(stmt.get());
                    if (bytes > (ids.size() == 1 ? single_bytes : limits_.max_event_bytes) - batch.bytes)
                        throw ExecutionError(Error::request_limit, "Event data exceeds budget. Request fewer identifiers");
                    result.event = std::make_shared<const RetrievedEvent>(decode(stmt.get()));
                    batch.bytes += bytes;
                }
                require(rows == width, "Incomplete event lookup");
            }
            if (positions.size() != ids.size())
                for (auto& result : batch.results)
                    result.event = batch.results[first.at(result.ingestion_id)].event;
            return batch;
        });
    }

    AttachmentChunk SQLiteQueryExecutor::read_attachment(const AttachmentRequest& request)
    {
        return read(db_.get(), [&] {
            const auto stmt = lookup(db_.get(), request.ingestion_id, layout::attachment_lookup);
            // SQLite BLOB sizes fit int. Saturate oversized inputs before
            // binding so a missing event can still be distinguished from EOF.
            constexpr auto max_size = std::numeric_limits<int>::max();
            const auto offset = std::min<std::uint64_t>(request.offset, max_id);
            const auto length = std::min<std::uint64_t>({request.length, limits_.max_attachment_bytes, max_size});
            check(db_.get(), sqlite3_bind_int64(stmt.get(), 2, static_cast<std::int64_t>(offset)), Error::binding);
            check(db_.get(), sqlite3_bind_int64(stmt.get(), 3, static_cast<std::int64_t>(length)), Error::binding);
            find(stmt.get());
            const auto total = integer(stmt.get(), 0);
            require(total >= 0, "Negative attachment size");
            AttachmentChunk result{static_cast<std::uint64_t>(total), request.offset, {}};
            if (request.offset > result.total_size)
                throw ExecutionError(Error::invalid_range, "Offset beyond end of attachment");
            const auto expected = std::min(length, result.total_size - request.offset);
            require(sqlite3_column_type(stmt.get(), 1) == SQLITE_BLOB, "Expected binary attachment");
            const auto* bytes = static_cast<const std::byte*>(sqlite3_column_blob(stmt.get(), 1));
            if (expected && !bytes)
                throw ExecutionError(Error::resource, "Cannot read attachment bytes");
            require(static_cast<std::uint64_t>(sqlite3_column_bytes(stmt.get(), 1)) == expected,
                    "Unexpected attachment length");
            if (expected)
                result.data.assign(bytes, bytes + expected);
            return result;
        });
    }

} // namespace logweaver::impl::query
