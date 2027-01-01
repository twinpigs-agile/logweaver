# W4.2 identifier delivery verification

Historical measurements of schema v4. See [W4.3](sqlite-performance.md) for the current layout and identity contract.

## Result and interface

[ADR 0020](adr/0020-identifier-only-query-results-and-on-demand-event-retrieval.md) changes the physical result of
[SQL generation](weaveql-sql-generation.md#result-layout) and the
[local execution contract](weaveql-query-execution.md). A logical event
still exposes every WeaveQL field. There is no projection syntax.
W4.1 grammar behavior is recorded [separately](weaveql-language-verification.md#w41-grammar-conformance-verification).

The final [C++20 declarations](../src/query/executor.hpp) have three
operations, with two overloads for selection.

```cpp
QueryChunk execute(const AnalyzedProgram&, const QueryRequest&);
QueryChunk execute(const AnalyzedSearch&, const QueryRequest&);
EventBatch get_events(std::span<const IngestionId>);
AttachmentChunk read_attachment(const AttachmentRequest&);
```

The [complete example](weaveql-query-execution.md#eight-operations-in-one-example)
covers historical chunks, visible rows, missing entries, smaller requests,
singletons, navigation, increments and attachments. It compiled and ran
against an isolated SQLite fixture with a 65,537-byte attachment. The
language reference example also compiled.

- QueryChunk owns a vector of signed 64-bit IDs in [1, INT64_MAX].
  Count alone bounds a chunk. Keep the original page and interval state,
  fixed offset, parameters, clock and exclusive positions across calls.
  On interval exhaustion the caller can acknowledge U regardless of gaps.
- EventBatch owns one EventResult per input position. An empty event
  pointer indicates a missing row. Repeated IDs share immutable events.
  Input count includes duplicates and misses. Charge only distinct
  available events against the aggregate payload budget. Check the cost
  before copying each event. A single-position request may exceed that
  budget. Otherwise request_limit advises fewer identifiers. Every error
  discards the entire response. No event pagination or consumed counter exists.
- Attachments use the original explicit range interface. Retention may
  remove an event between any two reads. Loading never repeats selection,
  substitutes a match or changes the watermark.

Removed complete-event delivery and byte accounting from execute, the
single-event API and its SQL, and the assumption that a selection row
contains payload columns. The existing decoder and accounting apply to
event retrieval. The query layer adds no dependencies, indexes or persistent
state. Logging API and ABI, storage v8, SQLite v4, ingestion assignment,
deduplication, retention, source schedules and daemon collection are unchanged.

## Statements and actual plans

For the first page of `time >= @1970-01-01T00:00Z`, the optimized Linux
build produced this SQL, with line breaks added. The parameters are the
100,000 horizon, epoch zero and 1,001 including lookahead.

```sql
SELECT m.ingestion_id FROM events AS m
WHERE m.ingestion_id <= ?1 AND m.utc_ns >= ?2 AND ((m.utc_ns >= ?2))
ORDER BY m.ingestion_id ASC LIMIT ?3
```

```text
SEARCH m USING INDEX events_ingestion_id (ingestion_id<?)
```

The [ordered lookup SQL](weaveql-sql-generation.md#ordered-event-lookup)
binds one ID per distinct request key in each VALUES group. The executor
uses the returned ordinal to address the original position. SQLite row
order is immaterial. The connection variable limit and 64 cap each group.
One read transaction covers every group. Reset and rebind full groups,
then prepare a shorter tail if needed. For 64 IDs the measured plan was

```text
CO-ROUTINE requested
SCAN 64 CONSTANT ROWS
SCAN r
SEARCH m USING INDEX events_ingestion_id (ingestion_id=?) LEFT-JOIN
```

The singleton plan used SCAN CONSTANT ROW with the same indexed search.
Adding ORDER BY r.position produced USE TEMP B-TREE FOR ORDER BY on the
joined group. Neither plan sorted the full events table. For 500 repeats
of the prepared 64-row query, stepping and inspecting message lengths
averaged 2.952 ms without sorting and 3.100 ms with sorting. Direct
placement avoids that temporary sort.

## Functional verification

Ten focused cases passed on each SQLite configuration. Some cover more
than one group. Existing cases were adapted to load event details explicitly.

| Group | Evidence and outcome |
| --- | --- |
| A | W42_A and W42_A_C verify a single INTEGER result column, sparse IDs, independent count and logical limits. The original ownership fixture checks embedded zeros after removal and reader destruction. |
| B | W42_B_K, W4, W4.1 and W2 through W3.3 cover exact numbers, text, tuples, subqueries, FIRST/LAST/SINGLE, aggregates, NULL, parameters, offsets, calendar and binary predicates. All 38 tutorial programs still match expected IDs. |
| C | W42_A_C and bidirectional history check 105, 109, 120 after 100 across two chunks, descending anchors, retries, retention and an unchanged horizon. |
| D | W42_D and interval fixtures check late rows, filtered and empty intervals, fixed U during partial selection and acknowledgment of 30 after delivering 20. |
| E | W42_E checks empty, singleton, both directions, arbitrary order, duplicate, missing, all-missing and INT64_MAX requests. |
| F | W42_F and exact-byte tests verify inclusive limits, excess count, duplicate charging, oversized singleton and whole-request failure in a later SQL group. |
| G | W42_G verifies 1, 10, 100, 1,000 and 10,000 shuffled positions with 17 available variables. Tracing counted 1, 1, 6, 59 and 589 group executions. Each call returned the complete list. |
| H | W42_H removes selected IDs before batch, repeat and attachment reads. Surviving positions and earlier owned data remain intact. |
| I | W31_A and W31_C exercise 4 MiB blobs under a 64 KiB SQLite length limit, explicit content comparisons at normal limits and bounded slices. |
| J | W42_J and existing lifetime tests check no SQL for empty input, transaction denial, preparation and representation errors, invalid IDs, missing rows, limits and rollback. Autocommit, no active transaction and no residual statements are asserted. |
| K | W42_B_K selects a navigation hit with the original parameters, then independently loads its text and +600 source offset. |
| L | Full results below include the parser, SQLite, client, rings, daemon, collection and persistence. |

## Measurements

A local C++ harness compared the W4.1 and W4.2 Linux x64 Release libraries
under WSL using the same SQLite 3.53.4 static library, -O3 -DNDEBUG,
one synthetic database and default reader limits. The 100,000 rows had
48, 256 or 1,024 message bytes in rotation. Every hundredth event had a
64 KiB attachment. Selection matched all rows. Both implementations used
100 chunks and accumulated IDs into a reserved vector. Times use a steady
clock and include API calls and accumulation. The first-chunk timer ends
on return. After one warm-up, medians use five passes.

| Measure | W4.1 | W4.2 |
| --- | ---: | ---: |
| Select 100,000 matches | 2.607 s | 2.174 s |
| Throughput derived from median | 38,365/s | 45,992/s |
| First 1,000 matches | 54.79 ms | 44.84 ms |
| Cumulative application result bytes | 73,566,480 | 800,000 |

The previous total uses W3 accounting, including 280 bytes per event
object plus owned text. The ID index measured 800,000 bytes of element
capacity. One million elements would occupy 8,000,000 bytes at exact
capacity. Neither figure measures resident memory. A result position
uses 24 bytes on this build, separately from its shared payload.

The simulated viewer fetched 100 rows at zero-based positions 0, 80,000
and 80,050. Those three independent calls accounted for 220,700 event
bytes including the repeated overlap. The ID array plus those payloads
totaled 1,020,700 bytes, about 98.6% below full delivery by this measure.
The 300 result positions add 7,200 bytes. No cross-call cache was enabled.
These are cumulative application data volumes, excluding SQLite workspace,
temporary structures, allocation overhead and attachment content. They
do not measure physical reads or network traffic.

Each lookup cell below is the mean of 50 calls in milliseconds after
one warm-up, with statement tracing enabled. Sparse lists start at one
with stride 97. Shuffled lists permute those same IDs using a seeded
generator. Statement counts exclude BEGIN and COMMIT.

| Positions | Contiguous | Sparse | Shuffled | Lookup statements per call |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 0.074 | 0.077 | 0.082 | 1 |
| 50 | 2.490 | 2.177 | 2.251 | 1 |
| 100 | 5.439 | 4.624 | 5.059 | 2 |
| 1000 | 50.300 | 28.590 | 30.163 | 16 |

Old single lookup averaged 0.070 ms over 500 calls without tracing.
Preparing and finalizing one lookup statement 500 times averaged 14.2,
84.9 and 102.2 microseconds for 1, 50 and 64 slots. Full payload retrieval
in 100 independent requests of 1,000 took a median 2.482 s after selection.
Adding the two medians gives roughly 4.66 s, 1.79 times the previous
complete scan. This is a real cost for consumers reading every event.
OS caching, concurrent machine load, data distribution and SQLite plans
affect all timings. No target or general speed guarantee follows.

## Regression and limitations

| Build | W4.1 | W4.2 |
| --- | ---: | ---: |
| Windows x64 MinGW Debug | 517/517 | 525/525 |
| Windows x64 MinGW Release | 517/517 | 525/525 |
| Windows MSVC x86 Release without SQLite | 310/310 | 310/310 |
| Windows MSVC x86 Release with SQLite | 517/517 | 525/525 |
| Linux x64 WSL Debug | 522/522 | 530/530 |
| Linux x64 WSL Release | 522/522 | 530/530 |
| Linux x64 WSL Debug ASan | 522/522 | 530/530 |
| Linux x64 WSL Debug UBSan | 522/522 | 530/530 |

All requested configurations were available. No skips or reported
sanitizer failures. Ordinary Release query targets have no sanitizer
flags. Fault definitions remain confined to crash and mutex tests.
A separate Release build with testing disabled built the query library,
daemon and client. The client DLL still exports logweaver_initialize and
logweaver_write and imports Windows and MinGW libraries without SQLite
or GoogleTest. macOS was outside the requested matrix.

For a future communication protocol preserve separate selection tokens,
complete event responses and byte ranges. Define database-instance lifetime
before sharing cached objects across tabs or reconnects. Distinguish a
successful missing position from a rejected request, and define framing
independently of SQL groups. Budget transport overhead separately.
The current API detects neither database replacement nor stale caller
contexts. SQLite can still process full blobs internally. No transport,
viewer or persistent identity was introduced.

## Complete W4.1 and W4.2 working-tree inventory

Relative to 327d5b8. Build products and local measurements are excluded.

### Modified files (28)

~~~text
README.md
docs/README.md
docs/adr/0011-weaveql-sql-generation.md
docs/adr/0013-pull-based-weaveql-execution.md
docs/adr/README.md
docs/source-offsets.md
docs/viewer-design.md
docs/viewer-navigation.md
docs/weaveql-execution-verification.md
docs/weaveql-language-verification.md
docs/weaveql-language.md
docs/weaveql-query-execution.md
docs/weaveql-sql-generation.md
docs/weaveql-sql-verification.md
openspec/specs/weaveql-execution/spec.md
openspec/specs/weaveql-ir/spec.md
openspec/specs/weaveql-language/spec.md
openspec/specs/weaveql-sql/spec.md
src/query/executor.hpp
src/query/parser.cpp
src/query/sql.hpp
src/query/sqliteexecutor.cpp
src/query/sqliteexecutor.hpp
src/query/sqlitegenerator.cpp
src/query/sqlitelayout.hpp
tests/query/test_execution.cpp
tests/query/test_language.cpp
tests/query/test_sql.cpp
~~~

### New files (14)

~~~text
docs/adr/0020-identifier-only-query-results-and-on-demand-event-retrieval.md
docs/weaveql-identifier-verification.md
openspec/changes/archive/2027-01-01-enforce-weaveql-grammar/.openspec.yaml
openspec/changes/archive/2027-01-01-enforce-weaveql-grammar/design.md
openspec/changes/archive/2027-01-01-enforce-weaveql-grammar/proposal.md
openspec/changes/archive/2027-01-01-enforce-weaveql-grammar/specs/weaveql-language/spec.md
openspec/changes/archive/2027-01-01-enforce-weaveql-grammar/tasks.md
openspec/changes/archive/2027-01-01-select-weaveql-identifiers/.openspec.yaml
openspec/changes/archive/2027-01-01-select-weaveql-identifiers/design.md
openspec/changes/archive/2027-01-01-select-weaveql-identifiers/proposal.md
openspec/changes/archive/2027-01-01-select-weaveql-identifiers/specs/weaveql-execution/spec.md
openspec/changes/archive/2027-01-01-select-weaveql-identifiers/specs/weaveql-ir/spec.md
openspec/changes/archive/2027-01-01-select-weaveql-identifiers/specs/weaveql-sql/spec.md
openspec/changes/archive/2027-01-01-select-weaveql-identifiers/tasks.md
~~~
