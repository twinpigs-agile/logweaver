# WeaveQL query execution

[ADR 0020](adr/0020-identifier-only-query-results-and-on-demand-event-retrieval.md) separates
selection from event loading. [ADR 0027](adr/0027-event-index-timestamps.md) adds original timestamps to the index. Keep [pull execution](adr/0013-pull-based-weaveql-execution.md)
and [textual WeaveQL](weaveql-language.md). See the
[N2.2 results](rpc-n22-verification.md), [W4.2 verification](weaveql-identifier-verification.md) and
[historical W3 report](weaveql-execution-verification.md).

## Interface and ownership

Only event reads expose the optional original signed minutes
in `RetrievedEvent::utc_offset_minutes`. This differs from the query clock
offset. Derive the [source-local calendar](source-offsets.md) from the
delivered UTC time and minutes. Keep unknown distinct from zero.

Include [executor.hpp](../src/query/executor.hpp) for the backend-independent
C++20 contract in `logweaver::impl::query`. The four virtual methods are

- `QueryChunk execute(const AnalyzedProgram&, const QueryRequest&)`
- `QueryChunk execute(const AnalyzedSearch&, const QueryRequest&)`
- `EventBatch get_events(std::span<const IngestionId> ids)`
- `AttachmentChunk read_attachment(const AttachmentRequest&)`

The two execute overloads share one implementation. W1 analyzes the program
once. The [W2 generator](weaveql-sql-generation.md) compiles each requested
window with bound values. SQLite evaluates all filters, including binary
predicates. Execution delivers ID and time pairs in ingestion order.

Since W3.1, selecting a field of a nested event or the size of its
attachment uses a [narrow intermediate projection](weaveql-sql-generation.md#collections)
inside the same statement. A reader can select a PID without making an
intermediate copy of an unrelated large message or attachment. Only get_events delivers a message. SQLite limits continue to apply
to actual requested values, including explicit binary comparisons.

Enable `LOGWEAVER_BUILD_SQLITE_QUERY` and link `logweaver_query_sqlite`.
The option defaults to the daemon setting and can be enabled independently.
[SQLiteQueryExecutor](../src/query/sqliteexecutor.hpp) takes a filesystem
path, optional `ChunkLimits` and optional `std::function<Timestamp()>` clock.
Each instance owns one read-only connection. Serialize calls on an instance.
Use separate instances for overlapping reads. The collector has its own
writer. Queries require neither the logging storage lock nor the rings.

`QueryChunk::entries` owns a contiguous vector of 16-byte
`EventIndexEntry{ingestion_id, time}` values. Both fields are signed 64-bit
integers. The native Timestamp wraps the exact occurrence time from
`events.utc_ns` without adjustment. Positions use the ID alone.
The chunk also carries resolved `start`, status and optional `next`. The optional
`first_id()` and `last_id()` follow delivery order and are absent on an
empty result. Entries describe matches at selection time. Retention can remove
their bodies before retrieval without invalidating the original timestamps. No query is repeated to fill a gap.

`EventBatch::results` owns a vector of `EventResult{ingestion_id, event}`
in the exact order supplied. The shared immutable event pointer is empty
only for an unavailable row. Duplicate inputs retain separate positions
and share payloads. The batch survives reader destruction. The operation
has no continuation or page status.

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
and its coordinates together. The executor checks numeric consistency
and database identity. The caller remains responsible for preserving the predicate.

`database_state()` on a reader or daemon returns the UUID and current
watermark in one snapshot. A reader validates and caches only the UUID
on open. The initial request reads both fields together and captures
`QueryOrigin::database_id`. Reuse the origin unchanged for retry, history,
navigation and increments. A foreign origin fails before event selection.
Close connections before replacing files. A copy or backup retains identity.
On reconnect follow [ADR 0022](adr/0022-persistent-database-identity.md).
Bare event IDs and attachment requests belong to their connection. Their
caller must keep them associated with the correct database.

| Request | Interpretation |
| --- | --- |
| `InitialRequest{page_size, direction, utc_offset_minutes, parameters}` | Default to UTC. Read the UUID and H from `database_state` and sample T once. Start at the selected end of history through H. Default order is ascending. |
| `HistoryRequest{origin, page_size, position, direction}` | Keep H, T and O. An optional position P in [0,H] excludes the anchor. Ascending returns IDs greater than P, descending returns IDs less than P, both bounded above by H. |
| `IncrementRequest{origin, page_size, acknowledged}` | Start L at H or use the last accepted upper bound. Capture U in this call. Deliver (L,U] in ascending order. |
| `Continuation{origin, page_size, remaining, page}` | Use a returned value directly. A historical page retains H, P and direction. An incremental page retains L, U and optional exclusive position C, with H ≤ L ≤ C ≤ U. Without C start after L. |

`QueryOrigin{clock, history, database_id, parameters}` retains the immutable bound values and holds T in `clock.now`, the signed offset O in
`clock.utc_offset_minutes` and H in `history`. Even an empty initial selection
establishes all three and the database UUID. The caller chooses −1439 through +1439 minutes at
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

| Status | Action after processing the returned entries |
| --- | --- |
| `more_in_page` | Request `*next` to continue the same logical page with its remaining allowance. |
| `more_pages` | This page is complete. Save `*next` with a full page allowance for the next page of the same operation. An interval still has work. |
| `exhausted` | No further match in this call's view. There is no next token. Only for an increment, `completed_through()` proposes U, even for an empty result. |

Advance only after processing succeeds. The next position is the last
**delivered** ID. For example, for H = 9 and matches 2, 5, 9, a descending
page of two with a one-ID limit returns 9 then 5. The next page starts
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

All four `ChunkLimits` settings must be positive. They are independent
of logical page size and any future transport block size.

| Setting | Default | Scope |
| --- | ---: | --- |
| max_entries | 1,000 | Entries per execute call |
| max_event_bytes | 1 MiB | Aggregate owned event data per get_events call |
| max_attachment_bytes | 256 KiB | Attachment bytes per range |
| max_event_ids | 1,000 | Input positions per get_events call |

Selection uses a count alone. Its SQL limit adds one lookahead to the
least of remaining allowance, max_entries and INT64_MAX minus one.
No message size affects page boundaries. One million entries occupy 16,000,000
element bytes, excluding unused capacity and execution metadata.

## Lookups and ranges

Pass positive IDs from the same database in any order. Empty input
returns an empty batch without SQL. Invalid IDs fail with invalid_request.
The position limit counts every missing or duplicate entry. `EventBatch::bytes`
charges each distinct available event once at sizeof(RetrievedEvent) plus
hostname, process, tag, message and attachment format byte lengths. This
excludes positions, map and allocation overhead, terminators, SQLite workspace
and binary content. A request for exactly one ID may exceed the byte budget.
Any other excess yields request_limit and no partial result. Choose a
smaller list. Even a repeated ID is a multi-position request.

Within one read transaction the reader deduplicates IDs and binds groups
of at most 64 distinct IDs or the lower connection variable limit. A
[VALUES join](weaveql-sql-generation.md#result-layout) returns an ordinal
for direct placement. Repeated full groups reuse the statement. Each
call releases all statements, including after failure.

`read_attachment({ingestion_id, offset, length})` accepts a positive ID
and returns `{total_size, offset, data}`. Start at zero and advance by
the actual bytes read. Request a positive length to make progress.
`has_more()` indicates an unread suffix. A zero length or an offset at
the end succeeds with empty data. Beyond the end yields invalid_range.
A missing event yields not_found, including after retention.

The indexed [range SELECT](../src/query/sqlitelayout.hpp) uses BLOB
`length` and guarded one-based `substr`. It clips the length to the configured
cap, SQLite's integer byte count and available suffix. Large offsets are
bounded for binding and validated against the total before returning.
The application copies only the selected portion. The v5 rowid layout permits incremental BLOB handles, but this API
continues to use bounded SQL slices. SQLite
can process a full BLOB internally, especially for content predicates or
repeated slices. No constant-memory or proportional-I/O guarantee follows.

## Transactions and errors

The constructor checks the existing schema with the shared validator
and registers W2 functions. It cannot create or upgrade a database. A
deferred `BEGIN` scopes each database read. Any watermark read and event SELECT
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
| `request_limit` | Reduce the requested ID list. |
| `not_found` | Handle an expired attachment source. |
| `database_mismatch` | Discard the foreign coordinates and invalidate the associated cache. Start a fresh query. |
| `unavailable`, `incompatible_schema`, `contention` | Check the file and version or retry transient contention later. |
| `generation`, `preparation`, `binding`, `evaluation` | Inspect the failing stage and diagnostic. |
| `representation`, `resource`, `transaction` | Discard the attempt and retain the last accepted position. |

## Eight operations in one example

Use an existing database file and a binary output stream. A new viewport
can request another independent subspan of the index at any time.

```cpp
#include "src/query/text.hpp"
#include "src/query/sqliteexecutor.hpp"
#include <algorithm>
#include <array>
#include <iostream>

using namespace logweaver::impl::query;

void browse(const std::filesystem::path& file, std::ostream& output)
{
    SQLiteQueryExecutor reader(file);
    const auto search = analyze_navigation("time >= @1970-01-01", "severity >= @error");
    const auto& program = search.program();

    // 1. Start an event index. Each execute owns its returned entries.
    auto part = reader.execute(program, InitialRequest{100'000});
    const auto origin = part.start.origin;
    std::vector<EventIndexEntry> index;
    const auto append = [&](const QueryChunk& c) {
        index.insert(index.end(), c.entries.begin(), c.entries.end());
    };
    append(part);

    // 2. Finish the logical page. Retain a next-page token separately.
    while (part.status == PageStatus::more_in_page) {
        part = reader.execute(program, part.next.value());
        append(part);
    }
    const auto next_page = part.next;

    // 3. Load just a visible window. Missing rows retain their positions.
    const auto display = [&](std::span<const EventIndexEntry> rows) {
        std::vector<IngestionId> ids;
        for (auto entry : rows)
            ids.push_back(entry.ingestion_id);
        const auto batch = reader.get_events(ids);
        for (const auto& row : batch.results) {
            if (row.event)
                std::cout << row.ingestion_id << ' ' << row.event->message << '\n';
            else
                std::cout << row.ingestion_id << " expired\n";
        }
    };
    const auto visible = std::min<std::size_t>(index.size(), 100);
    try {
        display(std::span<const EventIndexEntry>(index).first(visible));
    } catch (const ExecutionError& e) {
        if (e.code != ExecutionErrorCode::request_limit || index.empty())
            throw;
        // 4. Choose a smaller independent request after a limit failure.
        display(std::array{index.front()});
    }

    // 5. Navigate within the original historical context.
    const auto hit = reader.execute(search, HistoryRequest{origin, 1});
    display(hit.entries);
    if (const auto id = hit.first_id()) {
        // 6. A singleton is an ordinary list. Retention can intervene.
        const auto data = reader.get_events(std::array{*id});
        if (const auto& event = data.results.front().event) {
            std::cout << event->attachment.format << '\n';
            // 7. Read the attachment independently, one byte range at a time.
            try {
                for (std::uint64_t offset = 0; offset < event->attachment.size; ) {
                    auto range = reader.read_attachment({*id, offset, 65536});
                    output.write(reinterpret_cast<const char*>(range.data.data()),
                                 static_cast<std::streamsize>(range.data.size()));
                    if (!output)
                        throw std::runtime_error("Attachment write failed");
                    offset += range.data.size();
                }
            } catch (const ExecutionError& e) {
                if (e.code != ExecutionErrorCode::not_found)
                    throw;
                std::cerr << "Attachment expired. Discard any partial output.\n";
            }
        }
    }

    // 8. Keep arrivals separate while older history remains unfilled.
    std::vector<EventIndexEntry> arrivals;
    auto acknowledged = origin.history;
    auto update = reader.execute(program, IncrementRequest{origin, 2000, acknowledged});
    for (;;) {
        arrivals.insert(arrivals.end(), update.entries.begin(), update.entries.end());
        if (auto through = update.completed_through()) {
            acknowledged = *through;
            break;
        }
        update = reader.execute(program, update.next.value());
    }
    if (!next_page)
        index.insert(index.end(), arrivals.begin(), arrivals.end());
    // A real caller keeps next_page, arrivals and acknowledged for later.
}
```
