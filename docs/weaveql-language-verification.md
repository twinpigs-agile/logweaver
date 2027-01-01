# W4 implementation and verification

Historical verification. For the current ID-only delivery contract see
[W4.2 verification](weaveql-identifier-verification.md).

Review baseline d39b0df, 2027-01-01. Textual queries now use the same
typed analysis, SQLite generation and pull execution as constructed IR.
The additional approved source clock decision changes shared storage to
v8 and the database to v4. Existing files need matching older binaries.
Use a new location for the current formats. There is no automatic migration.

## Implementation stages and contracts

1. **W4.1** added typed declarations and immutable bindings. The first
   checkpoint passed 126 tests. External names, LET and $NOW share one
   ASCII case-insensitive namespace. An old test alias named $now became
   $sample to retain its original purpose with the newly reserved name.
2. **W4.2** added an owning UTF-8 lexer with byte spans, comments, escape
   sequences, signed boundaries and exact decimal conversion to nanoseconds.
   Groups A through C exercise tokenization and values.
3. **W4.3** documented precedence before implementing a hand-written
   parser. Precedence climbing constructs IR directly. Comparison chains,
   projected collections, tuple membership, subqueries and bit operations
   use the existing analyzer and generator. Ten W4 tests passed at this point.
4. **W4.4** added explicit NOCASE on eligible comparisons. SQLite folds
   text operands using native lower, including text leaves of tuples.
   Negative predicates preserve NULL. Eleven W4 tests passed.
5. **W4.5** added the combined text entry points, structured diagnostics
   and limits on source size, tokens, nesting and expression height.
   Fourteen W4 tests passed. Final regression also covers dependency
   expansion limits.
6. **W4.6** exercised execution, navigation and stable continuations.
   The tutorial test reads the [38 complete programs](weaveql-examples.md)
   from Markdown, parses and analyzes each, executes it against synthetic
   SQLite events and checks the ordered ingestion IDs.
7. **W4.7** integrated the reference, examples, source-offset extension,
   [accepted decisions 0016 through 0019](adr/README.md) and deltas across
   18 OpenSpec capabilities. ADR 0019 extends 0015. No decision awaits approval.

### Language and C++ interface

The definitive tables for this report are the [full EBNF](weaveql-language.md#grammar),
[precedence and associativity](weaveql-language.md#precedence-and-associativity),
[field types](weaveql-language.md#event-fields) and
[complete syntax, opcode and signature mapping](weaveql-language.md#opcode-and-function-reference).
A program has zero or more LET declarations, one filter and an optional
final semicolon. Navigation also accepts a standalone expression. A valid
program must establish an absolute time lower bound.

The [C++ example](weaveql-language.md#internal-c-interface) shows the final
call sequence in logweaver::impl::query. See [text.hpp](../src/query/text.hpp)
and [parameters.hpp](../src/query/parameters.hpp) for the declarations.

| Entry point | Result |
| --- | --- |
| lex(source) | Owned tokens with spelling, values and spans |
| parse_program(source), parse_expression(source) | Program or expression IR |
| analyze_text(source, declarations) | AnalyzedProgram |
| analyze_navigation(source, expression, declarations) | AnalyzedSearch |
| bind_parameters(plan, values) | Shared immutable Parameters |
| SQLiteGenerator{}.generate(plan, clock, delivery) | GeneratedQuery with bindings |
| execute_text(reader, source, request, declarations, values) | QueryChunk |

Declarations describe the schema of a reusable plan. Binding checks every
name and type before retrieval and owns the validated values. Nullable
scalars, tuples and a single outer list are supported. InitialRequest
passes shared ownership into QueryOrigin. DeliveryContext makes the same
bindings available to SQL generation. Source strings and input containers
may be destroyed. Retain the plan and origin across page requests, retries,
navigation and incremental reads. They preserve parameter values, $NOW
and the fixed execution offset. A new initial request can bind new values.

### Source clock extension

[Source offset behavior and layout](source-offsets.md) documents the system
calendar provider, interval discovery, publication and fallback. Both
explicit initialization and the first valid lazy write may pay the cost of
preparation. A failed initialization can retry. The opener prepares outside
the mutex and rechecks the mapped schedule under ownership before replacing
absent or expired coverage. The creator publishes in the staging file.
The daemon maintains coverage independently of SQLite availability.

Once initialized, every ordinary write uses only the existing lock and
fixed-size mapped data. Code review found no allocation or extra lock in
lookup. At most three intervals are checked. A miss after any idle period
leaves the offset unknown and the event writable. The signed minute value
travels through CRC validation, copies, collection, insertion, chunk and
individual event reads. The unknown code −32768 becomes SQL NULL. Known
UTC is zero. Event identity, ingestion order, attachment policy, retention
and the fixed query offset are preserved.

### Diagnostic examples

Byte ranges are zero-based and half-open. Locations are one-based. The
table spells out line endings using escapes.

| Input | Diagnostic | Byte range | Line, column |
| --- | --- | --- | --- |
| `time >= $NOW - 1h\nAND severity >= @eror` | unknown_constant | [34,39) | 2, 17 |
| `-- edit\r\n'β' = oops(1)` | unknown_function | [16,20) | 2, 7 |
| `time >= $now - $window` with declared but unbound duration | missing_parameter | [15,22) | 1, 16 |
| `time >= ` at end of input | incomplete_expression | [8,8) | 1, 9 |

## Representative generated SQL

Captured by WeaveQLSql.W4_K_ElapsedAndSourceSql with only line breaks
adjusted. The history fixture uses ingestion horizon 8, limit 20 and
$NOW at 50 ns. Numbered placeholders represent bound values. The first
query matched the constructed IR output and returned IDs 5, 6, 7 and 8.
The other two returned no rows on this fixture with unknown offsets.
The source-range case uses execution offset +60 minutes. The others use
UTC. Separate calendar tests exercise successful source projections.

`time >= $NOW - 1h AND severity >= @error`

~~~sql
WITH q1 AS MATERIALIZED (SELECT lw_integer(?2 - ?3) AS v)
SELECT m.storage_id, m.counter, m.record_crc, m.ring, m.received_ns,
m.time_base, m.monotonic_ns, m.utc_ns, m.hostname, m.process, m.pid, m.tid,
m.severity, m.tag, m.message, m.format, length(m.blob) AS attachment_size,
m.utc_offset_minutes, m.ingestion_id
FROM events AS m
WHERE m.ingestion_id <= ?1 AND m.utc_ns >= (SELECT v FROM q1)
AND (((m.utc_ns >= (SELECT v FROM q1)) AND (m.severity >= ?4)))
ORDER BY m.ingestion_id ASC LIMIT ?5
~~~

`time >= $NOW - 1d AND @09:00 <= local_time < @18:00`

~~~sql
WITH q1 AS MATERIALIZED (SELECT lw_integer(?2 - ?3) AS v)
SELECT m.storage_id, m.counter, m.record_crc, m.ring, m.received_ns,
m.time_base, m.monotonic_ns, m.utc_ns, m.hostname, m.process, m.pid, m.tid,
m.severity, m.tag, m.message, m.format, length(m.blob) AS attachment_size,
m.utc_offset_minutes, m.ingestion_id
FROM events AS m
WHERE m.ingestion_id <= ?1 AND m.utc_ns >= (SELECT v FROM q1)
AND (((m.utc_ns >= (SELECT v FROM q1))
AND ((?4 <= lw_tod(CASE WHEN m.utc_offset_minutes IS NOT NULL THEN m.utc_ns END, m.utc_offset_minutes))
AND (lw_tod(CASE WHEN m.utc_offset_minutes IS NOT NULL THEN m.utc_ns END, m.utc_offset_minutes) < ?5))))
ORDER BY m.ingestion_id ASC LIMIT ?6
~~~

`time >= $NOW - 1d AND FIRST({}).local_time.date = @2026-12-01`

~~~sql
WITH q1 AS MATERIALIZED (SELECT lw_integer(?2 - ?3) AS v),
q2 AS (SELECT ingestion_id, utc_offset_minutes, utc_ns FROM events AS q3 WHERE q3.ingestion_id <= ?1 AND q3.utc_ns >= (SELECT v FROM q1)),
q4 AS MATERIALIZED (SELECT utc_offset_minutes, utc_ns FROM q2 ORDER BY ingestion_id ASC LIMIT 1)
SELECT m.storage_id, m.counter, m.record_crc, m.ring, m.received_ns,
m.time_base, m.monotonic_ns, m.utc_ns, m.hostname, m.process, m.pid, m.tid,
m.severity, m.tag, m.message, m.format, length(m.blob) AS attachment_size,
m.utc_offset_minutes, m.ingestion_id
FROM events AS m
WHERE m.ingestion_id <= ?1 AND m.utc_ns >= (SELECT v FROM q1)
AND (((m.utc_ns >= (SELECT v FROM q1))
AND (lw_date(CASE WHEN (SELECT utc_offset_minutes FROM q4) IS NOT NULL THEN (SELECT utc_ns FROM q4) END, (SELECT utc_offset_minutes FROM q4)) = ?4)))
ORDER BY m.ingestion_id ASC LIMIT ?5
~~~

## Functional results

All listed groups passed in the SQLite configurations. Counts refer to
test cases. Individual cases exercise multiple inputs.

| Group | Passed | Coverage |
| --- | ---: | --- |
| W4-A | 1 | Bytes, UTF-8 and comments |
| W4-B | 2 | Literal conversion, signs and constants |
| W4-C | 1 | Temporal literals and exact durations |
| W4-D | 2 | Grammar, precedence and bit operations |
| W4-E | 3 | Resolution, shared lifetime and scalar binding |
| W4-F | 1 | Tuple and list membership |
| W4-G | 1 | Subqueries and reductions |
| W4-H | 1 | Text matching and NOCASE |
| W4-I | 3 | Locations, limits and text interfaces |
| W4-J | 2 | Continuations, source metadata and tutorial |
| W4-K | 1 | Generated SQL and IR equivalence |
| W1, W2, W2.1, W2.2 | 43, 15, 13, 7 | IR, analysis, SQL, comparison and precision |
| W3, W3.1, W3.2, W3.3 | 19, 8, 7, 13 | Reads, field selection and calendar behavior |
| Additional calendar execution | 3 | Absolute instants, repeated hours, leap day and nested projections |

The SQLite query suite comprises 146 tests. The focused run passed 33
distinct cases across W4, OFFSET, CACHE and concurrent creation. These
counts overlap. The nine OFFSET cases cover A through I, including exact
frames, wrapped snapshots, collection, constraints, transaction outcomes
and retrieval. Seven CACHE cases cover A through R with additional checks
in existing creation and recovery cases.

- Explicit and first-write initialization use separate child processes
  with test-owned storage and an instrumented provider. The first event
  records +345 minutes without a daemon. After installing a synthetic
  expired interval, five more successful writes leave the provider count
  unchanged and record unknown. The retry and idempotence suite also passed.
- Reopening preserves valid coverage and replaces expired coverage.
  An unavailable initial provider permits creation and writing. Four
  competing creators share a single publication. Simultaneous publication
  and writing preserve records. Simulated transitions check both sides
  of the exact boundary.
- Daemon tests check provider calls outside the storage lock, recovery
  after unavailability and refresh on restart. Snapshot, iteration,
  eviction, interrupted publication and owner recovery remain covered.

## Regression matrix

| Target | Build directory under build | Passed |
| --- | --- | ---: |
| Windows x64 MinGW Debug | Debug | 508/508 |
| Windows x64 MinGW Release | w2-win-release | 508/508 |
| Windows MSVC x86 Release without SQLite | phase3c-x86 | 302/302 |
| Windows MSVC x86 Release with SQLite | w32-msvc | 508/508 |
| Linux x64 Debug under WSL | phase3d-linux | 513/513 |
| Linux x64 Release under WSL | iid-release | 513/513 |
| Linux x64 Debug ASan under WSL | phase3d-address | 513/513 |
| Linux x64 Debug UBSan under WSL | phase3d-undefined | 513/513 |

All requested configurations were available. No skipped cases or reported
sanitizer errors. MSVC with SQLite emitted the existing C4805 warning in
sqliteschema.cpp at line 87 for an sqlite3_int64 and bool comparison.
macOS was outside this matrix.

The Windows Release build with BUILD_TESTING disabled also built the
SQLite query library, client and daemon. Fault definitions were confined
to crash and mutex test targets in test builds. The client DLL export and
import inspection found logweaver_initialize and logweaver_write, Windows
and MinGW dependencies and no SQLite or GoogleTest dependency. Installed
headers and src/logger.cpp are unchanged.

## Cost of source metadata

Windows x64, MinGW GCC 15.2.0, Ninja Release, -O3 -DNDEBUG, static client,
tests and daemon disabled. Compare the archived baseline with the W4
tree in seven fresh processes each, alternating order and using a new
local directory per process. Each run warms up with 5,000 writes before
timing 50,000 writes per message size, INFO, tag perf, no blob, 256 KiB
ring. The v8 normal case uses known +345 minutes. The table gives the
median of seven values for each statistic in nanoseconds. Timing overhead
is included and no performance threshold is implied.

| Operation | Mean | p50 | p95 | p99 |
| --- | ---: | ---: | ---: | ---: |
| v7 write 48 bytes | 2191.5 | 2100 | 2200 | 2600 |
| v8 write 48 bytes | 2281.3 | 2200 | 2400 | 2800 |
| v7 write 512 bytes | 3060.6 | 3000 | 3200 | 3800 |
| v8 write 512 bytes | 3146.8 | 3100 | 3100 | 3900 |
| v8 missing, 48 bytes | 2270.5 | 2200 | 2600 | 2800 |
| v7 after pause, 48 bytes | 14875.0 | 14200 | 22200 | 53300 |
| v8 after pause, valid | 15713.0 | 14100 | 22900 | 42400 |
| v8 after pause, expired | 15123.0 | 14300 | 23300 | 40000 |
| v8 adjacent intervals and CRC | 97.7 | 100 | 100 | 200 |
| Publish under held lock | 483.6 | 500 | 500 | 600 |
| Publish including lock | 849.5 | 800 | 900 | 1000 |
| Prepare from system provider | 92035.8 | 89200 | 110700 | 134100 |
| Revalidate reusable schedule | 1438.3 | 1400 | 1600 | 1800 |

Mean write latency rose 4.1% and 2.8% respectively. Reciprocal rates
were about 456k to 438k and 327k to 318k writes/s. Pause samples used
100 writes after requested 2 ms sleeps, excluding sleep time. Expiry
was synthetic. These measurements do not predict actual suspend/resume
latency. Adjacent selection alternated across a boundary 50,000 times
under an existing lock. Publication used 20,000 iterations per mode.
The shared provider ran 500 full preparations and 5,000 revalidations
with no transition. Timer resolution, OS scheduling and machine load
limit interpretation, particularly for small samples.

The collection adds 44 bytes once. The record header grows from 101 to
103 bytes. In a 256 KiB ring with 120 bytes of state, ideal packed counts
at total payload sizes 0, 64 and 512 bytes change from 2594 to 2543,
1588 to 1569 and 427 to 426. Wrapping and variable lengths affect occupancy.

SQLite 3.45.1 under WSL used fresh 4096-byte page databases, the respective
events DDL and indexes, 50,000 synthetic rows, 48-byte decimal messages and
empty attachments. dbstat totals below are for the events table alone.
The mixed sample cycles through +345, −300, +60 and NULL.

| Schema and minutes | Payload bytes | Table page bytes | Added payload per event |
| --- | ---: | ---: | ---: |
| v3 | 6734210 | 7892992 | 0 |
| v4 NULL or zero | 6784210 | 7999488 | 1 |
| v4 +60 | 6834210 | 8003584 | 2 |
| v4 +345 | 6884210 | 8200192 | 3 |
| v4 mixed | 6846710 | 7999488 | 2.25 |

## Limitations and next phase

- SQLite native case folding is ASCII-oriented. The parser and analyzer
  have [explicit limits](weaveql-language.md#diagnostics-and-limits).
  SQLite also limits variables and expressions. Dynamic lists cannot be
  materialized as scalar cells.
- The schedule samples at 15-minute intervals, assuming at most one
  transition per interval and two in a window. Manual zone changes may
  lag OS detection and the next minute poll. A stopped daemon cannot
  extend coverage. A POSIX client with TZ set skips seeding. Missing
  metadata never implies UTC.
- Next, exercise the text APIs and diagnostics with a viewer prototype.
  Test manual zone changes, sleep and restart on real Windows, Linux and
  macOS hosts. Measure contention and query latency on representative
  data before tuning the schedule or query limits.

## Source counts and file inventory

Physical C/C++ lines including comments and blanks. Touched columns count
whole changed and new files. Query rows are subsets.

| Scope | Files | Lines | Touched files | Lines in touched files |
| --- | ---: | ---: | ---: | ---: |
| Production including installed headers | 87 | 14545 | 39 | 10040 |
| Tests | 26 | 17134 | 15 | 13711 |
| Query production | 26 | 4496 | 20 | 4288 |
| Query tests | 6 | 4363 | 6 | 4363 |

### Modified files (71)

~~~text
CMakeLists.txt
README.md
docs/README.md
docs/adr/0015-fixed-utc-offsets-for-weaveql-calendar-operations.md
docs/adr/README.md
docs/viewer-design.md
docs/viewer-navigation.md
docs/weaveql-query-execution.md
docs/weaveql-sql-generation.md
docs/weaveql-temporal-semantics.md
openspec/config.yaml
openspec/specs/configuration/spec.md
openspec/specs/daemon-hosting/spec.md
openspec/specs/event-collection/spec.md
openspec/specs/event-insertion/spec.md
openspec/specs/event-records/spec.md
openspec/specs/logging-client/spec.md
openspec/specs/ring-storage/spec.md
openspec/specs/sqlite-persistence/spec.md
openspec/specs/storage-lifecycle/spec.md
openspec/specs/storage-recovery/spec.md
openspec/specs/weaveql-analysis/spec.md
openspec/specs/weaveql-execution/spec.md
openspec/specs/weaveql-ir/spec.md
openspec/specs/weaveql-operations/spec.md
openspec/specs/weaveql-queries/spec.md
openspec/specs/weaveql-sql/spec.md
openspec/specs/weaveql-types/spec.md
src/daemon/application.cpp
src/daemon/main.cpp
src/daemon/sqlitedatabase.cpp
src/daemon/sqlitedefinition.hpp
src/daemon/sqliteschema.cpp
src/daemon/sqlitestatement.hpp
src/platform/clock_posix.cpp
src/platform/clock_windows.cpp
src/query/executor.hpp
src/query/ir.hpp
src/query/operations.cpp
src/query/semantic.cpp
src/query/semantic.hpp
src/query/sql.hpp
src/query/sqliteexecutor.cpp
src/query/sqlitefunctions.cpp
src/query/sqlitegenerator.cpp
src/query/sqlitelayout.hpp
src/query/types.hpp
src/ringbuffer/binary.hpp
src/ringbuffer/record.cpp
src/ringbuffer/record.hpp
src/ringbuffer/ringbuffer.cpp
src/ringbuffer/ringbuffer.hpp
src/ringbuffer/ringbuffers.cpp
src/ringbuffer/ringbuffers.hpp
src/ringbuffer/storageformat.hpp
src/storage/README.md
src/storage/storage.cpp
tests/client/test_logger.cpp
tests/daemon/test_collector.cpp
tests/daemon/test_sqlitedatabase.cpp
tests/query/test_execution.cpp
tests/query/test_ir.cpp
tests/query/test_semantic.cpp
tests/query/test_sql.cpp
tests/query/test_types.cpp
tests/ringbuffer/test_record.cpp
tests/ringbuffer/test_ringbuffer.cpp
tests/ringbuffer/test_ringbuffers.cpp
tests/ringbuffer/test_ringsnapshot.cpp
tests/storage/test_config.cpp
tests/storage/test_storage.cpp
~~~

### New files (43)

~~~text
docs/adr/0016-typed-external-execution-parameters.md
docs/adr/0017-textual-weaveql-grammar-and-parser-architecture.md
docs/adr/0018-backend-native-case-insensitive-text-comparison.md
docs/adr/0019-preservation-of-original-event-utc-offsets.md
docs/source-offsets.md
docs/weaveql-examples.md
docs/weaveql-language-verification.md
docs/weaveql-language.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/.openspec.yaml
openspec/changes/archive/2027-01-01-implement-textual-weaveql/design.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/proposal.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/configuration/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/daemon-hosting/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/event-collection/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/event-insertion/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/event-records/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/logging-client/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/ring-storage/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/sqlite-persistence/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/storage-lifecycle/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/storage-recovery/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/weaveql-analysis/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/weaveql-execution/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/weaveql-ir/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/weaveql-language/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/weaveql-operations/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/weaveql-queries/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/weaveql-sql/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/specs/weaveql-types/spec.md
openspec/changes/archive/2027-01-01-implement-textual-weaveql/tasks.md
openspec/specs/weaveql-language/spec.md
src/daemon/offsets.hpp
src/platform/offset.hpp
src/query/lexer.cpp
src/query/lexer.hpp
src/query/names.hpp
src/query/parameters.cpp
src/query/parameters.hpp
src/query/parser.cpp
src/query/parser.hpp
src/query/source.hpp
src/query/text.hpp
tests/query/test_language.cpp
~~~

## W4.1 grammar conformance verification

Baseline 327d5b8. A standalone C++ probe linked against the unchanged W4
Debug libraries passed each filter through parse_program, analysis and
SQLite generation. With the prefix `time >= @2026-01-01 AND `, the three
unintended forms generated the same SQL grouping as their explicit variants.

| Original suffix | Explicit grouping accepted | New unexpected_token byte span in full program |
| --- | --- | --- |
| TRUE = NOT FALSE | TRUE = (NOT FALSE) | NOT [31,34) |
| local_time IS NULL = TRUE | (local_time IS NULL) = TRUE | = [43,44) |
| TRUE = NOT FALSE = FALSE | TRUE = (NOT (FALSE = FALSE)) | NOT [31,34) |

Prefix parsing previously entered level 3 regardless of the required
minimum. An ungrouped NOT could therefore absorb another comparison in
a level 6 operand. Also, the infix loop tracked prior comparisons only.
A NULL test could take another comparison, and tighter operations could
resume after a closed predicate. The baseline parsed `message IS NULL + 1`,
`pid IN (1,2) * 3` and `pid = 1 NOCASE + 2`, leaving unrelated errors to
analysis. Prefix parsing now honors the minimum. Completing a comparison
or NULL test restricts the following operators to repeated NULL tests,
AND and OR. Parentheses start fresh. The published EBNF is unchanged.

### W41-H grammar coverage

Each A through G row group has one C++ test, H has two. The typed tree
checks compare analyzed operands against explicit IR, including types,
edge order and modifier placement. The SQLite test checks eleven ordered
selections. The tutorial test also executed all 38 W4 programs.

| Production or level | Tests | Focus |
| --- | --- | --- |
| name, variable, constant, literal and lexical subrules | W4-A/B/C, W41-F | UTF-8, comments, escapes, bases, UUID, temporal precision, suffix versus subtraction |
| program, standalone | W4-E/I, W41-G/H | LET termination, final semicolon, navigation and spans |
| primary, arguments, call, selection, term | W4-D/F/G, W41-E/H | Lists, tuples, nested calls, order and limit boundaries |
| 11 postfix | W41-H, W4-F/G | Fields, tuple projection and components |
| 10 unary | W41-D | Right nesting and signs |
| 9 concat | W41-D/G | Left nesting between unary and product |
| 8 product, 7 sum, 6 bits | W41-D/H | Left grouping, modulo, shifts and parentheses |
| 5 comparison, equality, order, candidates, match | W41-A/C/E/F/H | Chains, membership, negative text matches and NOCASE |
| 4 test | W41-B/G | Repetition, comparison boundary and grouped results |
| 3 negation | W41-A/G | Right nesting and forbidden operands |
| 2 andExpr, 1 expr | W41-A/E/H | Left grouping and conjunction before disjunction |

Direction changes in ordered chains remain semantic errors. Syntactically
valid grouping does not guarantee compatible types. Coverage samples each
production and does not exhaust arbitrary combinations or recursive depths.
Existing parser limits, SQL semantics, public client ABI and storage v8
and SQLite v4 layouts remain unchanged.

Windows x64 Debug and Release and MSVC x86 with SQLite passed 517/517
each. MSVC x86 without SQLite passed 310/310. Linux x64 under WSL passed
522/522 each in Debug, Release, ASan and UBSan. No skips or sanitizer
diagnostics. Initial sandboxed Windows runs could not access mutex markers.
The complete reruns used the normal OS environment.

W4.1 changed src/query/parser.cpp, tests/query/test_language.cpp,
tests/query/test_sql.cpp, docs/weaveql-language.md, this report and
openspec/specs/weaveql-language/spec.md. The enforce-weaveql-grammar
archive contains .openspec.yaml, proposal.md, design.md, tasks.md and
specs/weaveql-language/spec.md.
