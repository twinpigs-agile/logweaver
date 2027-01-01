# WeaveQL SQL verification

Historical verification. For the current ID-only delivery contract see
[W4.2 verification](weaveql-identifier-verification.md).

See [W3.1 nested event fields](#w31-nested-event-fields) for the projection changes. [W3 verification](weaveql-execution-verification.md)
covers the new physical attachment length and local executor.

See [W2.2 exact mixed numeric comparisons](#w22-exact-mixed-numeric-comparisons) for numeric behavior and the [W2.1 follow-up](#w21-follow-up) for tuple alignment and navigation.

## Phase W2 historical report

## Compiler boundary

[SQL generation](weaveql-sql-generation.md) gives the C++ call sites,
typed binding table, exact result layout, runtime rules, helper functions
and generated SQL with historical, incremental and navigation examples.

The [virtual interface](../src/query/sql.hpp) accepts an analyzed W1
program, a caller-supplied clock, one page description and an optional
search expression analyzed in the program's scope. The SQLite implementation
returns one read-only statement and an owned vector of W1 values. SQL slot
?1 maps to element zero. Columns 1 through 17 carry the original event,
including its storage UUID and counter. Column 18 carries ingestion_id for
delivery only. The compiler needs no connection. The connection adapter
registers helpers and binds individual parameters.

For a history ending at 8, two rows after 3 are 4 and 5. Two before 6 are
5 and 4. An increment from 3 through 7 resumed after 5 returns 6 and 7.
Searching after 2 for severity at least error finds 5. Removing the search
predicate recovers 4, 5 and 6 around the match. These results use the
synthetic event IDs from the functional fixture.

## Opcode coverage and runtime choices

The table accounts for all 46 [W1 opcodes](../src/query/ir.hpp). Each row
identifies representative execution tests. Some operand shapes have
limitations described below. These tests do not exhaust combinations of
types, nesting depth or connection settings.

| Opcode | Behavior exercised | Group |
| --- | --- | --- |
| `add`, `subtract`, `multiply` | Numeric results and exact signed nanoseconds. Overflow yields NULL. | B, C, D |
| `divide`, `modulo` | Real quotient including duration ratios, integer remainder with dividend sign. Zero divisors yield NULL. | B, C |
| `negate`, `abs` | Signed negation and numeric magnitude. INT64_MIN fails with NULL. | B, C |
| `equal`, `not_equal` | Typed equality, including BLOB comparison and three-valued results. | A, C, D |
| `less`, `less_equal`, `greater`, `greater_equal` | Strict and inclusive bounds, adjacent comparisons in chains, ascending severity. | B, C, G |
| `logical_and`, `logical_or`, `logical_not` | SQL truth tables. Only true passes a filter. | C |
| `is_null`, `is_not_null` | Test presence, including tuples whose components are all NULL. | C, D |
| `in`, `not_in` | Scalar or row membership. Unmatched nullable candidates can yield unknown. Empty candidates produce false or true respectively. | D, F |
| `exists`, `count` | Test for or count positions. Duplicates and NULL positions participate. Empty returns false or zero. | D |
| `list`, `tuple` | Preserve sequence order, tuple positions and event alignment. Candidate collections have their own source. | D |
| `contains`, `starts_with`, `ends_with` | Case-sensitive literal tests including embedded zeros and empty suffixes. | C |
| `like` | Case-sensitive pattern with percent and underscore wildcards. | C |
| `concat`, `substring`, `length` | Preserve NUL. One-based UTF-8 character slices, character counts, byte counts for blobs and position counts for lists. | C, D |
| `lower`, `upper`, `trim` | ASCII case changes and edge space removal. | C |
| `round`, `floor`, `ceil` | Exact integer results. Real rounding uses SQLite precision rules, with floor and ceiling toward opposite infinities. | C |
| `sqrt`, `power` | Real result, NULL for invalid domains or nonfinite results. | C |
| `sum`, `avg` | Skip NULL. Empty or all-NULL input gives NULL. AVG is real. SQLite reports integer SUM overflow as a step error. | D |
| `min`, `max` | Ignore absent elements, use value order including lexicographic tuple order. Empty gives NULL. | D, F, H |
| `first`, `last` | Preserve end positions including NULL after ordering and logical limit. Empty gives NULL. | D |
| `single` | A count guard exposes one position only. Empty, duplicate pairs and larger sequences give NULL. | B, D |

W1 now marks potentially failing arithmetic nullable while preserving the
result kind. The analyzer checks a search Boolean in the primary scope.
It retains the primary time constraints. No SQL syntax entered the IR.

The deterministic SQLite functions propagate NULL. Groups B and C check
`lw_integer` and `lw_real` for precision and finite results. C exercises
`lw_floor`, `lw_ceil`, `lw_sqrt` and `lw_power` without depending on
optional math extensions. C also checks `lw_length`, `lw_substring` and
`lw_like` on UTF-8 text with embedded zeros. See the
[adapter source](../src/query/sqlitefunctions.cpp) for registration and binding.

## Functional verification

Each [SQL test](../tests/query/test_sql.cpp) uses its own local temporary
database initialized by the daemon's schema implementation. The fixture
writes synthetic events separately from the read-only retrieval connection.
It prepares the generated statement, checks the tail and read-only status,
binds typed values, steps through the result and checks expected rows.
Several scenarios share a fixture to test changes between pages.

| Group | Passed tests per SQLite configuration | Observations |
| --- | ---: | --- |
| A | 3 | Full layout and values, one statement, ownership, deterministic slots, changed clocks, invalid inputs and backend limits |
| B | 2 | Time intersections, both chain directions, shared NOW, unknown endpoints, signed extrema and exact arithmetic |
| C | 2 | Numeric, logical, text, binary, pattern, severity and chain expressions |
| D | 4 | Ordered reductions, empty and nullable values, composite presence, aliases, aligned fields and independent candidate sets |
| E | 1 | Both directions, gaps, retention, inserts between requests and fixed visibility |
| F | 1 | Late arrivals, paging through a fixed interval, changed nested results, retention and maximum ID |
| G | 1 | Next and previous hits, shared bindings, local time restrictions, surrounding events and invalid predicates |
| H | 1 | Nine executed statements and their plans across eight categories |
| **Total** | **15** | All passed on each of the six SQLite-enabled builds |

| CTest configuration | Passed / total | W2 execution |
| --- | ---: | --- |
| Windows x64 Debug | 409 / 409 | Yes |
| Windows x64 Release | 409 / 409 | Yes |
| Windows x86 Release | 282 / 282 | Generator compilation and W1 only for WeaveQL |
| Linux x64 Debug | 414 / 414 | Yes |
| Linux x64 Release | 414 / 414 | Yes |
| Linux x64 Debug with AddressSanitizer | 414 / 414 | Yes |
| Linux x64 Debug with UndefinedBehaviorSanitizer | 414 / 414 | Yes |

All 43 W1 tests passed in each configuration, including updated expectations
for arithmetic nullability. The x86 configuration omits SQLite and the daemon.
The separate Windows x64 Release test build used local GoogleTest. The
ordinary Release builds use no sanitizer flags. The Linux builds ran in WSL.

The regression runs include client, ring and collection tests, plus daemon
and SQLite persistence tests where enabled. Source and build-target review
found no changes to the exported logging API, ABI declarations, client
dependencies or hot path. Verification covered source and build targets.
No binary ABI comparison was performed. Ring format 7 and SQLite schema 3 are unchanged. There
is no new migration, textual parser, network protocol, service or viewer.

## Observed SQLite plans

The Windows x64 fixture recorded the following EXPLAIN QUERY PLAN
properties. The tests check expected IDs independently of index choice.
For simple cases they also check for indexed search and absence of OFFSET.
Plan text and choices may change with statistics, data and SQLite version.

| Request | Observed operations |
| --- | --- |
| Forward, backward, incremental | SEARCH m USING INDEX events_ingestion_id with the applicable bounds |
| Time equality, time range | SEARCH m USING INDEX events_utc_ns followed by USE TEMP B-TREE FOR ORDER BY |
| Combined interval, next error | SEARCH m USING INDEX events_ingestion_id with both position bounds |
| Nested PID membership | Two events_ingestion_id searches, LIST SUBQUERY and bloom filter |
| Time equal to nested minimum | Two events_utc_ns searches, SCALAR SUBQUERY and temporary B-tree for output order |

No full events scan or repeated sort appeared in these samples. An index
on occurrence time can require a separate sort into ingestion order.
Membership can allocate an internal candidate set. Wider reductions over
tuples or records may repeat scalar projections, and additional ordering
keys may require more sorting. These are small functional fixtures with
no throughput or memory guarantee.

## Limits and W3 recommendations

- SQLite has no native list-valued cell for a sequence computed per event
  and selected dynamically by a reduction. For example, using that FIRST
  result as a membership candidate list raises `unsupported_shape` in A.
  Explicit nested lists with statically selectable positions are covered
  in D. A later extension could retain a relational key for the chosen row
  and its elements. Avoid flattening away positions or NULL information.
- The generator bounds numbered parameters and compound list tables.
  Check the actual connection limits, helper registration and prepare,
  bind and step errors in a separate execution layer. Include cancellation
  and resource limits before serving large queries.
- Acquire a consistent read view, watermark and execution time in the
  caller. Preserve them for the interval. Test lookahead, acknowledgment,
  retries, retention and database replacement at that boundary. Advance
  through empty intervals only after confirming exhaustion.
- Exercise SQLite on x86 when a matching dependency configuration is
  available. Profile larger data distributions before considering indexes.
  A future text frontend should produce the existing IR and use W1 analysis.

## Decision, specifications and file inventory

[ADR 0011](adr/0011-weaveql-sql-generation.md) is Accepted. The
[OpenSpec change](../openspec/changes/archive/2026-12-31-generate-weaveql-sql/design.md)
adds SQL generation, shared search analysis and arithmetic nullability.
No ADR is awaiting acceptance.

| Area | Modified files | New files |
| --- | --- | --- |
| Build and indexes | `CMakeLists.txt`, `README.md`, `docs/README.md`, `docs/adr/README.md` | `docs/adr/0011-weaveql-sql-generation.md` |
| Documentation | `docs/viewer-design.md`, `docs/viewer-navigation.md` | `docs/weaveql-sql-generation.md`, `docs/weaveql-sql-verification.md` |
| Query compiler | `src/query/operations.cpp`, `src/query/semantic.cpp`, `src/query/semantic.hpp` | `src/query/sql.hpp`, `src/query/sqlitegenerator.hpp`, `src/query/sqlitegenerator.cpp`, `src/query/sqlitefunctions.hpp`, `src/query/sqlitefunctions.cpp` |
| Tests | `tests/query/test_semantic.cpp` | `tests/query/test_sql.cpp` |
| OpenSpec | `openspec/config.yaml`, `openspec/specs/weaveql-analysis/spec.md`, `openspec/specs/weaveql-operations/spec.md` | `openspec/specs/weaveql-sql/spec.md` |

New files under `openspec/changes/archive/2026-12-31-generate-weaveql-sql/`
are `.openspec.yaml`, `proposal.md`, `design.md`, `tasks.md`,
`specs/weaveql-analysis/spec.md`, `specs/weaveql-operations/spec.md`
and `specs/weaveql-sql/spec.md`.

## W2.1 follow-up

The preceding sections preserve the original W2 results. This section
records the corrections, their verification and the current limitations.
See the [updated generator contract](weaveql-sql-generation.md) and
[change design](../openspec/changes/archive/2026-12-31-refine-weaveql-sql/design.md).

### Reproduction on W2

The original 15 SQL tests passed in the Windows x64 Debug fixture. Seven
new tests failed before the generator was changed. Each used a fresh local
SQLite database. Boolean checks run the expression, its negation, IS NULL
and IS NOT NULL against the same first event. This distinguishes unknown
from false even though both reject a row in WHERE.

| Case | W2 observation | W2.1 result |
| --- | --- | --- |
| A = ((1,2),5,NULL), B = (NULL,5,(7,8)) | Equality and IN were false. Inequality and NOT IN were true. | All four are unknown in both operand orders. |
| ((1,2),3) and (NULL,3) | Comparison raised “Mismatched comparison width” and membership raised “Inconsistent list width”. | Both execute and yield unknown. Replacing 3 on the right by 4 makes equality false. |
| Nullable nested tuple extrema | Mixed widths failed while building the list. | Absent outer tuples are skipped. Inner positions determine lexicographic order. |
| Search with foreign local source ID | Pairing two independent results selected ID 1 instead of 2. | The separate-predicate call is unavailable. Both properly analyzed searches return ID 2. |
| FIRST of aligned PID and literal 4, tested for absence | SQL referenced ?1, ?2 and ?4. Slot 3 had no name. | SQL uses ?1, ?2 and ?3. No value for 4 is allocated. |
| Explicit list of 501 positions | The compiler rejected more than 500 terms. | 501 and 750 positions both execute. |

### Typed components and NULLs

W2 flattened each side independently. Equal widths could conceal shifted
positions, while unequal widths could reject compatible values. These
are the actual equality fragments from the first case, in order.

```sql
((?3, ?4, ?5, ?6) = (?7, ?8, ?9, ?10))

((1, 1, ?3, ?4, ?5, ?6, ?6, ?6) = (1, ?7, ?7, ?7, ?8, 1, ?9, ?10))
```

Both versions bind 5 at ?5 and ?8. Only the second puts them in the
same logical position. The repeated ?6 and ?7 are typed NULL bindings.
Each covers a missing pair and its presence column. W1's common type
calculation determines the projection, including integer-to-real promotion
only at compatible numeric positions. A chain applies this rule to each
adjacent pair, retaining a single interior expression.

An absent pair is represented as (NULL,NULL,NULL). A present pair of
NULLs is (1,NULL,NULL). IS NULL observes the first position. The same
distinction survives list construction, aliases and reductions. A missing
statically resolved list also retains the full width of its element when
reduced. Tests caught a sorting issue during development. SQLite interprets
a bare integer ORDER BY key as a result column number. Constant presence
keys are omitted, so MIN and MAX select all fields from the same event.

### Navigation and parameters

The virtual interface has separate three-argument overloads for
`AnalyzedProgram` and `AnalyzedSearch`. Both take the same execution and
delivery contexts and share a private compilation path. Only semantic
analysis constructs the pair. The const `program()` accessor permits
retrieval of surrounding events with the same bindings, time scope and
local identities. The caller still supplies the watermark and clock.

Presence-only reductions skip component generation. Previously the unused
constant took the third slot and the statement ended with `LIMIT ?4`.
The new fragment uses `(SELECT 1 FROM q2 AS q1 ORDER BY q1.ingestion_id ASC
LIMIT 1) IS NULL` and the page ends with `LIMIT ?3`. COUNT and EXISTS
retain their projection shortcuts. The fixture checks parameter count,
each numbered name and its reverse index on every prepared retrieval
and plan. It binds the owned values and repeats retrieval after copying
and moving a query. There is no textual placeholder rewriting.

### Functional results

| Group | Passed per SQLite build | Coverage |
| --- | ---: | --- |
| A | 3 | Equal and unequal tuples, recursive NULLs, ordering, chains, empty tuples, mixed numbers, temporal and binary types, incompatible types |
| B | 2 | Nullable probes and candidates, membership, duplicates, correlated lists, aligned limited projections and aliases |
| C | 4 | Presence, FIRST, LAST, SINGLE, MIN, MAX, nested reductions, missing lists and whole-row extrema |
| D | 1 | Compile-time interface checks, independent search identities and surrounding pages. The original navigation group and E exercise clocks, filters and both directions. |
| E | 2 | Slot accounting, projections, repeated bindings, limits, fixed NOW, navigation and ownership |
| F | 1 | Two record endpoints, repeated time ranges, indexed pages and four list sizes |
| **Total** | **13** | In addition to the original 15 W2 SQL tests |

| CTest configuration | Passed / total |
| --- | ---: |
| Windows x64 Debug | 422 / 422 |
| Windows x64 Release | 422 / 422 |
| Windows x86 Release | 282 / 282 |
| Linux x64 Debug | 427 / 427 |
| Linux x64 Release | 427 / 427 |
| Linux x64 AddressSanitizer | 427 / 427 |
| Linux x64 UndefinedBehaviorSanitizer | 427 / 427 |

All seven builds passed the 43 W1 tests. Six SQLite-enabled builds ran
all 28 SQL tests. Windows x86 compiled the generator without SQLite execution.
The ordinary Release builds have no sanitizer flags. W2.1 changes no client
targets, exported logging interfaces, storage formats, schema or migrations.

### Efficiency review

These are Windows x64 Debug observations from EXPLAIN QUERY PLAN and
generated SQL length. No elapsed-time or exact plan assertions are used.

- **Reduced events.** W2 built 17 scalar expressions in C++ for each
  field access, then retained only the selected one. Two fields of the
  same FIRST produced two ordered subqueries. The observed plan had two
  time-index searches and two temporary sorts. W2.1 generates the requested
  field directly for event collections and caches one endpoint CTE per
  source and direction. The FIRST statement shrank from 660 to 627 bytes
  and LAST from 664 to 629. Both plans now show one time-index search,
  one temporary sort and two reads of the materialized endpoint containing
  at most one row. The CTE can still carry the full event including its
  blob. Measure large payloads and single-field requests before further
  specialization. Plan structure alone does not measure execution counts.
- **Temporal constraints.** Keep both the explicit scope and original
  predicate. The simple case repeats `m.utc_ns >= ?2` with one binding.
  Eliminating terms generally requires proving equivalence for nullable
  bounds, AND and mixed chain edges. Historical and incremental examples
  with repeated bounds both used the ingestion index. No rewrite was needed.
- **Lists.** The compound fragment `SELECT 0 AS ordinal, ?3 AS v0 UNION
  ALL SELECT 1 AS ordinal, ?4 AS v0` becomes a local named table using
  `WITH q2(ordinal, v0) AS (VALUES (0, ?3), (1, ?4)) SELECT * FROM q2`.
  The local scope supports references to the enclosing event. Ordinals
  preserve position independently of SQLite scan order. For 500 elements
  the compound plan had 1,006 entries. The new plan had six, including
  materialization and a scan of 500 constant rows. SQLite can still allocate
  intermediate storage. The parameter ceiling remains 32,766.

| Explicit positions | W2 SQL bytes | W2.1 SQL bytes |
| ---: | ---: | ---: |
| 16 | 1,021 | 584 |
| 500 | 22,153 | 6,712 |
| 501 | Rejected | 6,725 |
| 750 | Rejected | 9,962 |

### Remaining limits and W3

Dynamic list-valued reductions still raise `unsupported_shape` when a
computed sequence would have to occupy one SQLite cell. Recursive tuples
and statically selectable explicit list positions are supported. A future
single-statement design could relate a selected sequence identity to rows
keyed by element ordinal, retaining a separate presence marker so empty
and absent remain distinct. This is a proposal. W3 should also measure
wide projections and large blobs, check connection limits and handle
preparation, cancellation and continuation in the execution layer.

### W2.1 file inventory

[ADR 0008](adr/0008-event-oriented-weaveql-query-model.md) and
[ADR 0011](adr/0011-weaveql-sql-generation.md) remain Accepted. No new
architectural decision is needed. The W2 inventory above remains historical.

- Modified compiler files are `src/query/operations.cpp`, `src/query/semantic.hpp`,
  `src/query/sql.hpp`, `src/query/sqlitegenerator.hpp` and `src/query/sqlitegenerator.cpp`.
- Modified tests and documentation are `tests/query/test_sql.cpp`,
  `docs/README.md`, `docs/weaveql-sql-generation.md` and `docs/weaveql-sql-verification.md`.
- Updated specifications are `openspec/specs/weaveql-analysis/spec.md` and
  `openspec/specs/weaveql-sql/spec.md`.
- New files under `openspec/changes/archive/2026-12-31-refine-weaveql-sql/`
  are `.openspec.yaml`, `proposal.md`, `design.md`, `tasks.md`,
  `specs/weaveql-analysis/spec.md` and `specs/weaveql-sql/spec.md`.

## W2.2 exact mixed numeric comparisons

[ADR 0012](adr/0012-exact-mixed-numeric-comparisons.md) defines the
cross-dialect rule. This section supersedes the W2.1 wording about numeric
promotion during projection. The historical test reports and archived
changes remain available above.

### Reproduction and correction

Before the compiler edit, all seven W2.2 tests failed in the Windows x64
Debug fixture. With A bound as INTEGER 9007199254740993 and B as REAL
9007199254740992.0, the local eight-event database gave these results.
The fixture checks the expression, its negation, IS NULL and IS NOT NULL
to distinguish false from unknown.

| Predicate | W2.1 matches | W2.2 matches | Correct result |
| --- | ---: | ---: | --- |
| A = B | 0 | 0 | False |
| (A,) = (B,) | 8 | 0 | False |
| A IN [B] | 8 | 0 | False |
| B IN [A] | 8 | 0 | False |
| B IN [A, 1.5] | 8 | 0 | False |
| FIRST([A, B]) = B | 8 | 0 | False |

Scalar equality already used `?3 = ?4`. Tuple projection converted A to
double and lost one unit. The old and new SQL fragments are shown in order.
The leading 1 denotes a present tuple.

```sql
((1, CAST(?3 AS REAL)) = (1, ?4))
((1, ?3) = (1, ?4))
```

The same projection affected the probe or the candidate column in IN.
The new singleton membership fragment is

```sql
?3 IN (SELECT q1.v0 FROM
       (WITH q2(ordinal, v0) AS (VALUES (0, ?4))
        SELECT * FROM q2) AS q1)
```

The logical type of a mixed numeric sequence remains real. W1 compatibility,
nullability, recursive shape and aligned source checks are unchanged.
The generator keeps each leaf's actual INTEGER or REAL representation.
SQLite compares the exact integer with the existing finite double. No new
scalar function, decimal reconstruction, epsilon or comparison cast is used.
W2.1's three expectations equating INT64_MAX to the double 2^63 were
corrected to false for tuple equality, membership and selection.

### Boundary matrix

The cells compare the integer row with the represented double column.
The same result holds for scalar and recursive tuple ordering. Singleton
membership matches exactly at equality.

| Integer | 9007199254740992.0 | 9007199254740994.0 |
| ---: | :---: | :---: |
| 9007199254740991 | < | < |
| 9007199254740992 | = | < |
| 9007199254740993 | > | < |
| 9007199254740994 | > | = |
| 9007199254740995 | > | > |

The next double below 2^53 equals 9007199254740991. The next above equals
9007199254740994. For the signed range, the tests use exact powers of two
and `std::nextafter`. No floating-point value is converted to an integer
to construct the oracle.

| Integer | Represented double | Relation |
| --- | --- | :---: |
| INT64_MIN | −2^63 − 2048 | > |
| INT64_MIN | −2^63 | = |
| INT64_MIN + 1 | −2^63 | > |
| INT64_MIN | −2^63 + 1024 | < |
| INT64_MIN + 1024 | −2^63 + 1024 | = |
| INT64_MAX − 1023 | 2^63 − 1024 | = |
| INT64_MAX | 2^63 − 1024 | > |
| INT64_MAX | 2^63 | < |
| INT64_MAX | 2^63 + 2048 | < |

### Membership, selection and arithmetic

Both orders of [A, 1.5] contain A and exclude B and integer 9007199254740992.
A NOT IN [B, 1.5] is true. With a NULL candidate and no definite match,
membership is unknown. Duplicates, empty lists, explicit VALUES, calculated
elements, event fields, aligned tuples and materialized variable bindings
are exercised. A navigation query over the two neighboring integer TIDs
selects only ID 2 for a tuple comparison with B.

FIRST, LAST, SINGLE, MIN and MAX preserve selected values. FIRST([A, B])
and MAX([A, B]) equal A. MIN([A, B]) equals B. Reversing the input does
not change the extrema. A logically real calculation can subsequently
round A to B. The generator forces real arithmetic before a binary
calculation when required and converts logically real SUM and AVG inputs
at the aggregate. Both SUM and AVG of [A, −B] yield real zero. An
integer-only SUM of [A, 0] remains exact. Integer overflow, division,
temporal precision and NULL rules retain their previous contracts.

### Functional verification and limits

The [SQL fixture](../tests/query/test_sql.cpp) constructs C++ IR, analyzes
it, prepares a single read-only statement, checks every parameter slot
and executes it against synthetic events in a temporary local database.
The seven new tests cover groups A–F. The shared A/F table checks 38
numeric pairs in both directions, all six comparisons, scalar and tuple
forms, negation and membership, plus two NULL cases. Other tests cover
the original inconsistency, chains, composite positions, explicit
candidates, event affinity and navigation, and arithmetic after selection.

| Configuration | Passed / total |
| --- | ---: |
| Windows x64 Debug | 429 / 429 |
| Windows x64 Release | 429 / 429 |
| Windows x86 Release | 282 / 282 |
| Linux x64 Debug | 434 / 434 |
| Linux x64 Release | 434 / 434 |
| Linux x64 AddressSanitizer | 434 / 434 |
| Linux x64 UndefinedBehaviorSanitizer | 434 / 434 |

All configurations passed 43 W1 tests. Each SQLite-enabled configuration
passed 15 W2, 13 W2.1 and 7 W2.2 SQL tests. Windows x86 compiled the
generator without the SQLite adapter or SQL execution tests. Ordinary
Release configurations had no sanitizer instrumentation.

Runtime reports on Windows x64 Debug and Linux x64 Debug and Release
identified SQLite 3.53.4. EXPLAIN QUERY PLAN showed indexed access via
events_ingestion_id for the mixed numeric search and incremental range,
and events_utc_ns for the temporal range. The search can sort the two
constant list positions internally. No cast is required on the indexed
event columns. These observations apply to the tested builds and fixtures.
Other SQLite versions and future dialects need their own checks. Precision
already lost during arithmetic cannot be recovered at comparison time.
The existing limit on dynamic list-valued reductions remains.

### W2.2 file inventory

- Compiler and tests updated in `src/query/sqlitegenerator.cpp` and `tests/query/test_sql.cpp`.
- Documentation updated in `docs/README.md`, `docs/adr/README.md`,
  `docs/weaveql-sql-generation.md` and `docs/weaveql-sql-verification.md`.
- New accepted decision in `docs/adr/0012-exact-mixed-numeric-comparisons.md`.
- Updated `openspec/specs/weaveql-types/spec.md`, `openspec/specs/weaveql-operations/spec.md`
  and `openspec/specs/weaveql-sql/spec.md`.
- New [OpenSpec change](../openspec/changes/archive/2026-12-31-preserve-exact-numeric-comparisons/design.md)
  under `openspec/changes/archive/2026-12-31-preserve-exact-numeric-comparisons/`
  with `.openspec.yaml`, `proposal.md`, `design.md`, `tasks.md`,
  `specs/weaveql-types/spec.md`, `specs/weaveql-operations/spec.md` and
  `specs/weaveql-sql/spec.md`.

## W3.1 nested event fields

### Reproduction and cause

Before changing the generator, the W3 reader test created five synthetic
events with 4 MiB zero-filled attachments. Only the test reader used
`SQLITE_LIMIT_LENGTH = 65536`, set after population. Ordinary delivery
and FIRST of projected PIDs returned their expected rows. PID access
after FIRST of complete events raised SQLite 18 (SQLITE_TOOBIG). The
same effect appeared for LAST, ordered and limited sources and byte
length. The W3 outer projection already omitted the binary value.

In the original SQL the shared endpoint forced a full record into a
temporary table even when its only consumer read PID. The following
fragments precede the same W3 main SELECT. The scalar consumer remains
`(SELECT pid FROM q3)`.

Before W3.1

```sql
WITH q1 AS (
  SELECT q2.* FROM events AS q2
  WHERE q2.ingestion_id <= ?1 AND q2.utc_ns >= ?2
), q3 AS MATERIALIZED (
  SELECT * FROM q1 ORDER BY ingestion_id ASC LIMIT 1
)
```

After W3.1

```sql
WITH q1 AS (
  SELECT ingestion_id, pid FROM events AS q2
  WHERE q2.ingestion_id <= ?1 AND q2.utc_ns >= ?2
), q3 AS MATERIALIZED (
  SELECT pid FROM q1 ORDER BY ingestion_id ASC LIMIT 1
)
```

### Choosing a projection

The generator records requested fields while resolving bindings and
compiling expressions. It renders the SELECT lists last. This avoids
duplicating the traversal of ordered sources, derived collections and
aliases. The source keeps required keys and values, and each endpoint
retains its own subset. Repeated fields are included once. FIRST and
LAST share the source definition but use separate directions. A consumer
of attachment size requests `length(blob) AS attachment_size` at the
event table and reads an integer from the endpoint.

A local SQL experiment materialized only ingestion ID and looked up PID,
host and TID in the same statement. Its plan used three additional
`SEARCH events USING INDEX events_ingestion_id (ingestion_id=?)` operations.
It passed the reduced limit with 756 SQL bytes and 152 VM steps. The
three-field projection used 667 bytes and 112 steps without these probes.
The experimental shape used fixed comparison literals and was not a
second compiler implementation. ID lookup could still help when very
wide selected values would travel through a sort. These measurements
support the projection for the metadata cases tested here.

A second failure appeared for the length of SINGLE's attachment. Even
with a size column, flattening the source into a bare aggregate could
retain the BLOB. Wrapping the projected input with LIMIT 2 before the
count resolved the failure for both a single event and multiple events.
The query still applies any original ordering and logical limit first.

### Measurements

Windows x64 Debug, five synthetic rows, historical horizon five and
one delivered row. The SQL fixture uses the existing seed data restricted
to five rows, each with a 4 MiB attachment. Each pair gives the original
and revised values. Statement counters were collected under ordinary
limits. The last column gives a separate 64 KiB reader check. A step
counts one SQLite VM instruction. It does not measure the size of a copy.

| Predicate or shape | SQL bytes | VM steps | Shared endpoint CTEs | Sorts | 64 KiB before / after |
| --- | ---: | ---: | ---: | ---: | --- |
| Ordinary selection | 366 / 366 | 44 / 44 | 0 | 0 | pass / pass |
| FIRST then PID | 555 / 570 | 95 / 78 | 1 | 0 | too big / pass |
| FIRST of PIDs | 528 / 541 | 65 / 65 | 0 | 0 | pass / pass |
| FIRST then PID, hostname and TID | 622 / 667 | 127 / 112 | 1 | 0 | too big / pass |
| LAST then the same three fields | 623 / 668 | 126 / 111 | 1 | 0 | too big / pass |
| FIRST by occurrence time | 580 / 595 | 143 / 107 | 1 | 1 | too big / pass |
| FIRST with nested LIMIT 3 | 590 / 605 | 119 / 86 | 1 | 0 | too big / pass |
| FIRST and LAST of one source | 647 / 664 | 143 / 109 | 2 | 0 | too big / pass |
| Length of FIRST attachment | 564 / 622 | 97 / 80 | 1 | 0 | too big / pass |
| FIRST attachment equals current BLOB | 560 / 577 | 94 / 77 | 1 | 0 | too big / too big |

All ten queries succeeded under ordinary limits. The number of endpoint
CTEs and the measured sort counts were unchanged in each pair.
Explicit columns increase SQL length. The three-field plan still showed
one MATERIALIZE, one nested ingestion-index range search and three scans
of the same one-row endpoint. The ordered case used the time index and
a temporary B-tree for the remaining order term. The limited source used
a coroutine. FIRST of PIDs used a scalar subquery without a materialized
endpoint. Two directions used separate searches on the shared definition.
None of these revised plans added an indexed lookup per field.

In the observed EXPLAIN output, the original PID query had an extra
ordinary Column read for the BLOB slot before the endpoint record was
built. The revised PID query showed only the outer length access. Size
selection showed length accesses at both levels. Explicit binary equality
still read content. No test depends on VM instruction addresses or flags.
The original wildcard in a flattenable PID collection was harmless in
this plan. Explicit projection also protects limited or reused sources
where flattening is unavailable. A wildcard over a narrowed two-row
input or the local VALUES table cannot introduce extra event columns.

COUNT and EXISTS retain the selection and omit unused projected values.
Composite presence tests retain the presence marker or a non-null record
field. Membership projects its aligned operands. Temporal bounds and
scalar bindings keep the existing one-statement parameter model. See
[W3.1 execution verification](weaveql-execution-verification.md#w31-execution-regression)
for coverage, remaining limits and the change inventory.
