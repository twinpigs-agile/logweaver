# W3 verification and implementation report

Historical verification. For the current ID-only delivery contract see
[W4.2 verification](weaveql-identifier-verification.md).

The [execution guide](weaveql-query-execution.md) includes a complete C++20
example covering eight operations. All W3 functional tests use temporary,
local databases created by the existing daemon initializer. The fixtures
use synthetic event rows and explicit state updates to control gaps, IDs,
retention and time. No running service or external data is required.

## 1. Architecture

A synchronous reader consumes W1 analyzed inputs, generates one W2 event
SELECT per pull, binds typed parameters and copies the result. The reader
and the collector share validation and statement helpers. Each executor
owns a separate read-only connection with registered W2 scalar functions.
Use one caller at a time per instance. Independent instances can overlap.
No connection pool, subscription or background scheduler is involved.

## 2. C++ contract

[QueryExecutor](../src/query/executor.hpp) declares two overloads of
`execute(const AnalyzedProgram&, const QueryRequest&)` and its
`AnalyzedSearch` counterpart returning `QueryChunk`, plus
`get_event(std::int64_t)` returning `RetrievedEvent` and
`read_attachment(const AttachmentRequest&)` returning `AttachmentChunk`.
[SQLiteQueryExecutor](../src/query/sqliteexecutor.hpp) accepts a path,
optional limits and an injectable clock. Failures throw `ExecutionError`
with a category and optional generation cause. A failed call returns no
partially successful chunk or progress token.

## 3. Delivered values

Events preserve source UUID, counter, CRC, ring, timestamps and monotonic
duration, host, process, PID, TID, severity, tag and message. The database
ingestion ID is a separate coordinate. Ordinary and individual results
include the attachment format and byte length only. A separate range
result owns its offset, total size and binary vector.

## 4. Lifetime

A chunk owns its events, explicitly sized strings, accounted bytes, status
and coordinates. Group A checks a move, another call, executor destruction
and row removal while retaining the original values. Group H repeats a
range and preserves bytes across connection closure and deletion.

## 5. Continuation contract

`InitialRequest` establishes origin (T,H). `HistoryRequest` restricts main
rows through H to positions strictly before or after P. `IncrementRequest`
samples U and starts after acknowledged L. A returned `Continuation` keeps
the origin, page size, remaining allowance and W2 page coordinates. Within
an increment only main rows after C through U are eligible. Nested history
extends through H or U. Keep the analyzed input and database identity
alongside the token.

Replay `start` to retry a resolved call. Consume `next` after success.
`more_in_page` deducts delivered rows. `more_pages` restores the page
allowance and keeps the operation's limits on ingestion IDs. `exhausted`
has no next token. Only an exhausted increment proposes U through
`completed_through()`, including when nothing matched. The caller accepts
progress. Lookahead never advances it.

## 6. Examples observed in tests

- With H = 8 and IDs 1, 3, 7, 8, page size two and chunk count one, the
  first page yielded 1 then 3. The next began at 7 even after 10 arrived.
  Looking backward and forward from 7 returned 3 and 8 respectively.
- For (1,5] with the same limits, IDs 2 and 3 filled one page. A repeat
  of the second call delivered 3 again. After removal of 4, the last call
  delivered 5 and proposed 5. ID 6 appeared in the next increment.
  The independent original historical view remained empty.

## 7. Fixed time

The first read samples T after reading the watermark. A deterministic
clock moved from noon to 13:00 and 15:00. History, navigation, aliases,
nested comparisons, retries and both intervals kept noon. A late 11:30
event qualified. The lower bound remained 11:00 even with an open upper
bound. A fresh initial query sampled 15:00.

## 8. Limits and accounting

Defaults are 1,000 events and 1 MiB, independent of the logical page.
The effective count is the minimum of remaining allowance, configured
count and INT64_MAX minus one. SQL allows one additional match. The
reader checks the remaining byte budget before copying a further row.
Charge the event object plus host, process, tag, message and format byte
lengths with checked arithmetic. The measure excludes attachment contents,
allocation overhead and SQLite internals. A million-event request with
two delivered events retained 999,998 positions. Tests also use maximum
unsigned page and size limits without large allocations.

## 9. Oversized events

With an 864-byte target on Windows x64 Debug, two ordinary rows preceded
two 8,192-byte messages. Each large event arrived alone and intact, then
the two remaining rows arrived together. The observed IDs covered 1
through 6 in order.

## 10. SQLite lifetime evidence

The fixture checked `sqlite3_db_readonly`, nonzero `sqlite3_get_autocommit`,
`sqlite3_txn_state(db, "main") == SQLITE_TXN_NONE` and absence of statements
via `sqlite3_next_stmt` after pulls, lookups and error paths. During the
clock callback, the original reader was in SQLITE_TXN_READ. A separate
writer deleted 1 and committed 2. Another reader saw 2, the original
query still saw 1, and replay through H = 1 was empty. The retained chunk
still contained 1. Denying COMMIT with a test authorizer exercised rollback,
an idle connection and a successful subsequent read.

## 11. Attachment retrieval

Lookup by positive ID uses `length(blob)` and guarded `substr` in one
statement. The default 256 KiB cap applies independently of event limits.
A zero-length request or an offset at EOF returns an empty portion.
An offset beyond EOF raises `invalid_range`. A missing or expired event
raises `not_found`. Tests cover very large inputs, clipped suffixes,
one-byte and empty BLOBs, zero bytes and repeated reads.

## 12. Physical costs

SQLite's incremental BLOB handle requires a rowid. The existing events
table uses WITHOUT ROWID. W3 copies only the selected portion to C++,
but SQLite can materialize the whole value internally. Repeated small
portions and predicates over binary data can be expensive. No peak
resident memory, disk-read bound or constant-memory claim was measured.

## 13. W2 and compatibility

The shared physical projection keeps 18 columns. Format remains column
16, column 17 now contains integer `length(m.blob) AS attachment_size`
and column 18 remains the ingestion ID, counting from one. W1 binary
operands and SQL predicates still use actual bytes. W2 tests check physical
names, type, length and binary equality. Existing exact mixed numeric and
recursive nullable tuple cases passed.

Public logging headers, client code, ring v7 and platform code have no
changes. The query libraries are separate CMake targets. This preserves
the logging API and ABI by source and build inspection with client
regressions. No independent binary ABI comparison was performed.
The three CREATE TABLE strings, ingestion and checkpoint SQL and writer
implementation from `SQLiteDatabase::Impl` onward matched the baseline.
Both paths use the same schema v3 checks. Only the writer can initialize
an empty database. No migration was added. Existing collection, retention,
logging and daemon diagnostic suites passed in their applicable builds.

## 14. Functional results by group

The [19 W3 tests](../tests/query/test_execution.cpp) group related scenarios.
Each group passed in all six SQLite-enabled suite runs.

| Group | Tests | Observations |
| --- | ---: | --- |
| A | 1 | Empty origin, populated rows, full identity, UTF-8, embedded zeros, ownership |
| B | 2 | Count and byte boundaries, lookahead, large limits, consecutive oversized rows |
| C | 1 | Bidirectional history, gaps, ties, page transitions, nested scope and deletion |
| D | 3 | Partial intervals, replay, late inserts, empty completion, changing nested results, INT64_MAX |
| E | 2 | Fixed time with open and closed upper bounds and an independent restart |
| F | 1 | Next and previous searches, bindings, extra temporal predicate and primary neighbors |
| G | 1 | Individual event metadata, indexed access, invalid and absent IDs |
| H | 2 | Range boundaries, byte-for-byte assembly, retention, index and independent state |
| I | 2 | Statement traces, overlapping reads, writes and snapshot release |
| J | 4 | Coordinates, schema, contention, generation, preparation, binding resource limit, evaluation, representation, commit and recovery |

Each SQLite-enabled run also passed 43 W1, 15 W2, 13 W2.1 and 7 W2.2 tests.
The x86 suite includes the 43 W1 tests.

## 15. Plans and measurements

Windows x64 Debug recorded the following results on synthetic fixtures.
These are observations for these inputs, without timing thresholds.

| Observation | Value |
| --- | --- |
| Ordinary event | 288 accounted bytes including 16 text bytes |
| Event with 8,192-byte message | 8,477 accounted bytes |
| One 4 MiB attachment and one ordinary neighbor | 576 accounted bytes combined |
| Reconstructed 65,539-byte BLOB | 16 portions of 4,096 bytes and a final 3 bytes |
| Initial pull and fresh increment | 4 statements each, including BEGIN, watermark, selection and COMMIT |
| Historical continuation, individual lookup and range | 3 statements each, including BEGIN and COMMIT |
| Event lookup plan | `SEARCH m USING INDEX events_ingestion_id (ingestion_id=?)` |
| Attachment lookup plan | `SEARCH events USING INDEX events_ingestion_id (ingestion_id=?)` |

Statement counts use SQLITE_TRACE_STMT after opening the reader. Schema
checks at construction are outside those counts. Plans use EXPLAIN QUERY PLAN.

## 16. Platform verification

| Configuration | Passed / run |
| --- | ---: |
| Windows x64 Debug | 448 / 448 |
| Windows x64 Release | 448 / 448 |
| Windows x86 Release | 282 / 282 |
| Linux x64 Debug under WSL | 453 / 453 |
| Linux x64 Release under WSL | 453 / 453 |
| Linux x64 Debug with AddressSanitizer | 453 / 453 |
| Linux x64 Debug with UndefinedBehaviorSanitizer | 453 / 453 |

Build flags were checked for query sources and tests. Ordinary Release
builds use no sanitizer flags. The separate Windows Release build without
tests also built the daemon and query libraries. The guide example passed
Windows x64 and MSVC x86 syntax checks and linked on Linux x64 with the
query, schema and SQLite libraries without the logging client. The x86
test configuration excludes the daemon and SQLite execution. W3 runtime
on x86, macOS and other architectures remains unverified.

## 17. Decisions and specifications

[ADR 0013](adr/0013-pull-based-weaveql-execution.md) is Accepted and
supersedes only the physical attachment delivery rule in
[ADR 0011](adr/0011-weaveql-sql-generation.md). No ADR awaits acceptance.
The [W3 design](../openspec/changes/archive/2026-12-31-execute-weaveql-queries/design.md)
covers one new execution capability and updates to IR, queries and SQL.
Strict validation passed for the change and all 23 specifications.

## 18. Working tree inventory

Modified files

- `CMakeLists.txt`, `README.md`, `docs/README.md`
- `docs/adr/README.md`, `docs/adr/0011-weaveql-sql-generation.md`
- `docs/viewer-design.md`, `docs/viewer-navigation.md`
- `docs/weaveql-sql-generation.md`, `docs/weaveql-sql-verification.md`
- `openspec/config.yaml`, `openspec/specs/weaveql-ir/spec.md`,
  `openspec/specs/weaveql-queries/spec.md`, `openspec/specs/weaveql-sql/spec.md`
- `src/daemon/sqlitedatabase.cpp`, `src/query/sql.hpp`,
  `src/query/sqlitegenerator.cpp`, `tests/query/test_sql.cpp`

New files

- `docs/adr/0013-pull-based-weaveql-execution.md`
- `docs/weaveql-query-execution.md`, `docs/weaveql-execution-verification.md`
- `src/daemon/sqliteschema.hpp`, `src/daemon/sqliteschema.cpp`,
  `src/daemon/sqlitestatement.hpp`
- `src/query/executor.hpp`, `src/query/sqliteexecutor.hpp`,
  `src/query/sqliteexecutor.cpp`, `src/query/sqlitelayout.hpp`
- `tests/query/test_execution.cpp`, `openspec/specs/weaveql-execution/spec.md`

New files under `openspec/changes/archive/2026-12-31-execute-weaveql-queries/`

- `.openspec.yaml`, `proposal.md`, `design.md`, `tasks.md`
- `specs/weaveql-execution/spec.md`, `specs/weaveql-ir/spec.md`,
  `specs/weaveql-queries/spec.md`, `specs/weaveql-sql/spec.md`

## 19. Limits of the result

A horizon excludes later arrivals. Retention can remove previously
observed matches and affect nested results. Callers must keep tokens
with the original database history and analyzed selection. Retry can
duplicate data. A new request without a resolved origin can resample
time. Byte targets cannot bound an indivisible event or SQLite's work
to find matches. No persistent session, automatic refresh, remote
transport, serialization, parser or viewer is implemented.

## 20. Recommendations for W4

Parse text into the existing W1 nodes and keep source ranges for diagnostics.
Send programs and navigation conditions through their existing analyzers.
Keep delivery coordinates and clock sampling outside the grammar. Test
equivalence against hand-built IR through W2 and W3, including numeric
boundaries, aliases, nested tuples, binary filters and search scope.
Add syntax-error tests with exact locations and keep transport policy
independent of parsing.

## W3.1 execution regression

The [SQL comparison](weaveql-sql-verification.md#w31-nested-event-fields)
records the original failure, both projection strategies, SQL excerpts,
ten plans and statement counters. The generator is the only production
source changed since W3. No query or attachment call, logging API or ABI,
ingestion path, runtime dependency, ring v7 format or SQLite v3 schema
changed. There is no migration. The W3 measurements above remain the
baseline for that phase.

### Functional results

Eight new tests use temporary SQLite databases and the existing synthetic
event fixtures. The reader-only 64 KiB limit was installed after population
and restored before reading content under ordinary limits. No production
connection setting changed.

| Group | Tests | Verified behavior |
| --- | ---: | --- |
| A | 2 | Five 4 MiB BLOBs, both PID forms in both directions, all 16 non-BLOB fields, empty FIRST and LAST, SINGLE with zero, one and many rows |
| B | 2 | Repeated fields through chained aliases, independent sources, time and severity ordering with ingestion ties, limits, tuple construction, record presence, membership, COUNT, EXISTS and ten plan shapes |
| C | 1 | Empty, three-byte, 64 KiB, 1 MiB and 4 MiB attachments, size through aliases and both reduction orders, binary comparisons, partial and full reads, unchanged chunk accounting |
| D | 1 | A nested event with five large text fields and a separate small result, exact comparison and delivery of a 131,077-byte message containing a zero byte, then continuation |
| E | 2 | Independent search and history, earlier nested records during increments, fixed U and NOW, retention, unknown predicates and negation, deterministic SQL and owned parameters, endpoint reuse |

The reader fixture checks autocommit, transaction state and statement
release after successful pulls. Existing tests continue to cover errors,
nullable recursive tuples and exact mixed numeric values. The two generator
tests execute real statements and verify numbered binding slots. No VM
instruction numbering, timing or exact resource counts are asserted.

| Configuration | Passed / run |
| --- | ---: |
| Windows x64 Debug | 456 / 456 |
| Windows x64 Release | 456 / 456 |
| Windows x86 Release | 282 / 282 |
| Linux x64 Debug under WSL | 461 / 461 |
| Linux x64 Release under WSL | 461 / 461 |
| Linux x64 AddressSanitizer | 461 / 461 |
| Linux x64 UndefinedBehaviorSanitizer | 461 / 461 |

Each SQLite-enabled suite passed 43 W1, 15 W2, 13 W2.1, 7 W2.2, 19 W3
and 8 W3.1 tests. Windows x86 compiled the generator and ran W1 but its
configuration excludes SQLite execution. Release query targets have no
sanitizer flags. A separate Windows Release build without tests succeeded.

### Scope and remaining limits

The 64 KiB checks establish that these statements can return the requested
metadata without an oversized intermediate SQLite value. They cannot
establish physical page reads, memory ceilings or performance across all
planners. A source reused by different expressions can carry the union
of their requested columns. Explicit content comparisons, ordering on
large fields and full message delivery can still require large SQLite
values. The separate range API and the original retention limits apply.

The W4 parser can target the same analyzed event model. Include both
field-access orders, binding aliases, binary length, nested ordering and
three-valued results in parser-to-executor comparisons. No W4 syntax or
parser implementation was added.

### W3.1 file inventory

Relative to the uncommitted W3 baseline, eight existing files changed.

- `src/query/sqlitegenerator.cpp`
- `tests/query/test_execution.cpp`, `tests/query/test_sql.cpp`
- `docs/weaveql-sql-generation.md`, `docs/weaveql-sql-verification.md`
- `docs/weaveql-query-execution.md`, `docs/weaveql-execution-verification.md`
- `openspec/specs/weaveql-sql/spec.md`

The [spec-driven change](../openspec/changes/archive/2026-12-31-narrow-weaveql-event-selections/design.md)
adds five files under `openspec/changes/archive/2026-12-31-narrow-weaveql-event-selections/` —
`.openspec.yaml`, `proposal.md`, `design.md`, `tasks.md` and
`specs/weaveql-sql/spec.md`. The optimization preserves ADRs 0008,
0011, 0012 and 0013 and requires no new architectural decision.
