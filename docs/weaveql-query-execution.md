# WeaveQL query execution

W3 reads events from an existing local LogWeaver database. See
[ADR 0013](adr/0013-pull-based-weaveql-execution.md) and the
[verification report](weaveql-execution-verification.md). The examples
use the analyzed C++ model directly. [Text input](weaveql-language.md) is available. Viewer state, polling,
serialization and transport are future work.

## Interface and ownership

Both chunk and individual reads expose the optional original signed minutes
in `RetrievedEvent::utc_offset_minutes`. This differs from the query clock
offset. Derive the [source-local calendar](source-offsets.md) from the
delivered UTC time and minutes. Keep unknown distinct from zero.

Include [executor.hpp](../src/query/executor.hpp) for the backend-independent
C++20 contract in `logweaver::impl::query`. The four virtual methods are

- `QueryChunk execute(const AnalyzedProgram&, const QueryRequest&)`
- `QueryChunk execute(const AnalyzedSearch&, const QueryRequest&)`
- `RetrievedEvent get_event(std::int64_t ingestion_id)`
- `AttachmentChunk read_attachment(const AttachmentRequest&)`

The two execute overloads share one implementation. W1 analyzes the program
once. The [W2 generator](weaveql-sql-generation.md) compiles each requested
window with bound values. SQLite evaluates all filters, including binary
predicates. Execution decodes the rows in the order selected by SQL.

Since W3.1, selecting a field of a nested event or the size of its
attachment uses a [narrow intermediate projection](weaveql-sql-generation.md#collections)
inside the same statement. A reader can select a PID without making an
intermediate copy of an unrelated large message or attachment. The final
event still includes its complete message. SQLite limits continue to apply
to actual requested values, including explicit binary comparisons.

Enable `LOGWEAVER_BUILD_SQLITE_QUERY` and link `logweaver_query_sqlite`.
The option defaults to the daemon setting and can be enabled independently.
[SQLiteQueryExecutor](../src/query/sqliteexecutor.hpp) takes a filesystem
path, optional `ChunkLimits` and optional `std::function<Timestamp()>` clock.
Each instance owns one read-only connection. Serialize calls on an instance.
Use separate instances for overlapping reads. The collector has its own
writer. Queries require neither the logging storage lock nor the rings.

Each call returns an ordinary value. `QueryChunk` owns a vector of
`RetrievedEvent`, its accounted byte count, resolved `start`, status and
optional `next`. The optional `first_id()` and `last_id()` follow delivery
order and are absent for an empty result. Events survive a new request,
retention and destruction of the reader. Keep just the continuation when
the data can be released.

Each event carries the database-local ingestion ID alongside its storage
UUID, counter, record CRC, ring, reception time, time base, monotonic
duration, occurrence time, host and process names, PID, TID, severity,
tag, message and `AttachmentInfo{format, size}`. Text is copied with explicit
byte lengths, including embedded zeroes. Attachment bytes are available
only through the range operation. The full binary field remains in the
logical event model.

## Starting, continuing and acknowledging

`QueryRequest` is a variant. Page sizes are positive 64-bit unsigned counts.
IDs refer to one continuous database history. Save the analyzed selection
and its coordinates together. The executor checks numeric consistency but
does not identify a replacement database or detect a changed predicate.

| Request | Interpretation |
| --- | --- |
| `InitialRequest{page_size, direction, utc_offset_minutes, parameters}` | Default to UTC. Read H from `database_state.last_ingestion_id` and sample T once. Start at the selected end of history through H. Default order is ascending. |
| `HistoryRequest{origin, page_size, position, direction}` | Keep H, T and O. An optional position P in [0,H] excludes the anchor. Ascending returns IDs greater than P, descending returns IDs less than P, both bounded above by H. |
| `IncrementRequest{origin, page_size, acknowledged}` | Start L at H or use the last accepted upper bound. Capture U in this call. Deliver (L,U] in ascending order. |
| `Continuation{origin, page_size, remaining, page}` | Use a returned value directly. A historical page retains H, P and direction. An incremental page retains L, U and optional exclusive position C, with H ≤ L ≤ C ≤ U. Without C start after L. |

`QueryOrigin{clock, history, parameters}` retains the immutable bound values and holds T in `clock.now`, the signed offset O in
`clock.utc_offset_minutes` and H in `history`. Even an empty initial selection
establishes all three. The caller chooses −1439 through +1439 minutes at
the start of a logical query. Pass the origin unchanged
to retain [calendar semantics](weaveql-temporal-semantics.md) on every page
and increment. A temporal generation failure carries its specific reason in
`ExecutionError::generation_code` and releases the read transaction.

For a navigation search,
pass the analyzed search with the same origin and a directional anchor.
A page of one finds the nearest matching event. Use the original program
for neighbors of that hit. Positions constrain only main candidates.
Nested queries still see retained history through H or U, including rows
before P, L or C. An increment never reissues older main rows just because
a nested result changed.

| Status | Action after processing the returned events |
| --- | --- |
| `more_in_page` | Request `*next` to continue the same logical page with its remaining allowance. |
| `more_pages` | This page is complete. Save `*next` with a full page allowance for the next page of the same operation. An interval still has work. |
| `exhausted` | No further match in this call's view. There is no next token. Only for an increment, `completed_through()` proposes U, even for an empty result. |

Advance only after processing succeeds. The next position is the last
**delivered** ID. For example, for H = 9 and matches 2, 5, 9, a descending
page of two with a one-event limit returns 9 then 5. The next page starts
below 5. Independently, if L = 9 and U = 15 and only 12 and 14 match,
a one-event page returns 12 with C = 12 for the next page. After 14 the
caller can accept 15. A later arrival at 16 belongs to a new interval.

Replay `start` for the same resolved request or retain an unconsumed
`next` on failure. A new initial request samples again. A new increment
can capture a different U. If the first call fails before returning any
context, no resolved token has been delivered. Retries can repeat events.
Retention can remove a row or change a nested result between calls, even
after positive lookahead. A horizon limits arrivals and provides no
persistent snapshot or exactly-once guarantee.

## Time, count and bytes

The default clock supplies Unix nanoseconds from the system clock. Every
use of `$NOW`, including aliases, nested queries, searches and later
increments, binds the original T. A query started at noon with a lower
bound of `$NOW - 1 hour` keeps 11:00 as its lower bound. Adding an upper
bound of `$NOW` also fixes the upper bound at noon. Start a new query to
resample time.

`ChunkLimits` defaults to 1,000 events, 1 MiB of event data and 256 KiB per
attachment request. All limits must be positive. A page of a million rows
requires no allocation for a million events. The SQL limit is one plus
the smallest of remaining page allowance, configured event count and
`INT64_MAX - 1`. One matching lookahead row distinguishes an exact ending
from more work. No whole-result count is needed. The reader may stop
earlier on bytes and does not copy or advance over the withheld row.

Charge each event `sizeof(RetrievedEvent)` plus the byte lengths of hostname,
process, tag, message and attachment format. Checked addition protects the
size calculation. This is a delivery measure. It excludes vector capacity,
allocator overhead, terminators, SQLite workspace and attachment contents.
A first event exceeding the target is returned alone with every field
intact. A future serialization block size is independent of both limits.

## Lookups and ranges

A positive ID suffices for `get_event` and `read_attachment`. Both inspect
the current database independently of any selection. The latter accepts
`{ingestion_id, offset, length}` and returns `{total_size, offset, data}`
with owned binary data. Start at zero and advance by the actual bytes read.
`has_more()` indicates an unread suffix. Request a positive length to
make progress. A length of zero is useful for metadata. An empty attachment
or an offset at the end succeeds with empty data. Beyond the end yields
`invalid_range`. A missing row yields `not_found`, including after retention.

The indexed [range SELECT](../src/query/sqlitelayout.hpp) uses BLOB
`length` and guarded one-based `substr`. It clips the length to the configured
cap, SQLite's integer byte count and available suffix. Large offsets are
bounded for binding and validated against the total before returning.
The application copies only the selected portion. The events table uses
`WITHOUT ROWID`, which precludes SQLite's incremental BLOB handle. SQLite
can process a full BLOB internally, especially for content predicates or
repeated slices. No constant-memory or proportional-I/O guarantee follows.

## Transactions and errors

The constructor checks the existing schema with the shared validator
and registers W2 functions. It cannot create or upgrade a database. A
deferred `BEGIN` scopes each call. Any watermark read and event SELECT
share that transaction. Local statements are finalized before commit
and the result is returned after commit. Exceptions unwind the statements
and the transaction guard rolls back an unfinished read. No request keeps
a cursor, read transaction or BLOB handle between calls.

Catch `ExecutionError` and inspect `code` and, for generator failures,
`generation_code`. Empty query results are successful. Errors discard
all rows accumulated by that call.

| Codes | Caller response |
| --- | --- |
| `invalid_request`, `invalid_continuation`, `invalid_limits`, `invalid_range` | Check sizes, coordinates and ID. |
| `not_found` | Handle an absent or expired event. |
| `unavailable`, `incompatible_schema`, `contention` | Check the file and version or retry transient contention later. |
| `generation`, `preparation`, `binding`, `evaluation` | Inspect the failing stage and diagnostic. |
| `representation`, `resource`, `transaction` | Discard the attempt and retain the last accepted position. |

## Eight operations in one example

Pass an existing database path and a binary output stream. The function
propagates failures other than a missing individual event. It prints each
chunk as it arrives. The saved page can be used after any intervening work.

```cpp
#include "src/query/sqliteexecutor.hpp"
#include <iostream>

using namespace logweaver::impl::query;

void browse(const std::filesystem::path& file, std::ostream& attachment_output)
{
    SQLiteQueryExecutor sqlite(file, {1000, 1024 * 1024, 64 * 1024});
    QueryExecutor& reader = sqlite;
    Program input{.query = {op(Opcode::greater_equal, Field::time, Value{Timestamp{0}})}};
    const auto search = SemanticAnalyzer::analyze_search(input,
        op(Opcode::greater_equal, Field::severity, NamedConstant{"error"}));
    const auto& primary = search.program();
    const auto show = [](const QueryChunk& part) {
        for (const auto& event : part.events)
            std::cout << event.ingestion_id << ' ' << event.message << '\n';
    };

    // 1. Start a logical page. Even an empty chunk establishes H and T.
    auto part = reader.execute(primary, InitialRequest{1'000'000});
    const auto origin = part.start.origin;
    auto acknowledged = origin.history;
    const auto first = part.first_id();
    show(part);

    // 2. Finish only this page. A saved next page has a fresh allowance.
    while (part.status == PageStatus::more_in_page) {
        part = reader.execute(primary, part.next.value());
        show(part);
    }
    const auto next_page = part.next;
    const auto last = part.last_id();

    // 3. Independent directional requests around a known event.
    if (last) {
        show(reader.execute(primary, HistoryRequest{origin, 10, last, Direction::descending}));
        show(reader.execute(primary, HistoryRequest{origin, 10, last, Direction::ascending}));
    }

    // 4. Drain one interval through U, including additional logical pages.
    auto update = reader.execute(primary, IncrementRequest{origin, 2000, acknowledged});
    for (;;) {
        show(update);
        if (auto through = update.completed_through()) {
            acknowledged = *through;
            break;
        }
        update = reader.execute(primary, update.next.value());
    }
    // Retain acknowledged for the next independent increment.

    // 5. Find the next error, then restore the primary filter around it.
    const auto hit = reader.execute(search, HistoryRequest{origin, 1, first});
    if (const auto id = hit.first_id()) {
        show(reader.execute(primary, HistoryRequest{origin, 5, id, Direction::descending}));
        show(hit);
        show(reader.execute(primary, HistoryRequest{origin, 5, id}));
    }

    if (first) {
        try {
            // 6. Read the current metadata for one event.
            const auto event = reader.get_event(*first);
            std::cout << event.attachment.format << ' ' << event.attachment.size << '\n';

            // 7. Consume successive owned portions without assembling the BLOB.
            std::uint64_t offset = 0;
            while (offset < event.attachment.size) {
                const auto bytes = reader.read_attachment({*first, offset, 64 * 1024});
                attachment_output.write(reinterpret_cast<const char*>(bytes.data.data()),
                                        static_cast<std::streamsize>(bytes.data.size()));
                if (!attachment_output)
                    throw std::runtime_error("Attachment write failed");
                offset += bytes.data.size();
                if (!bytes.has_more())
                    break;
            }
        } catch (const ExecutionError& error) {
            if (error.code != ExecutionErrorCode::not_found)
                throw;
            std::cerr << "Event no longer available\n";
        }
    }

    // 8. After any delay a new reader can resume the saved historical page.
    // The file must still represent the same database history.
    if (next_page) {
        SQLiteQueryExecutor reopened(file);
        show(reopened.execute(primary, *next_page));
    }
}
```
