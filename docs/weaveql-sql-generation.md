# WeaveQL SQL generation

[ADR 0011](adr/0011-weaveql-sql-generation.md) defines the boundary. W2
translates a resolved event selection into a single parameterized retrieval.
The [local executor](weaveql-query-execution.md) runs the statement on a
read-only connection and owns no logical cursor between calls.
The [text interface](weaveql-language.md) now produces this IR.

## Compile a page

The internal [C++ interface](../src/query/sql.hpp) lives in
`logweaver::impl::query`. The generator uses virtual dispatch once per
retrieval. Here is an example using the existing IR.

```cpp
Program input{.query = {op(Opcode::greater_equal, Field::time, Value{Timestamp{0}})}};
const auto program = SemanticAnalyzer::analyze(input);
const QueryContext clock{Timestamp{50}};
const DeliveryContext page{HistoricalPage{8, 3, Direction::ascending}, 2};
const SQLiteGenerator sqlite;
const SqlGenerator& generator = sqlite;
const GeneratedQuery result = generator.generate(program, clock, page);
```

The generator exposes two virtual overloads.

```cpp
virtual GeneratedQuery generate(const AnalyzedProgram&, const QueryContext&,
                                const DeliveryContext&) const = 0;
virtual GeneratedQuery generate(const AnalyzedSearch&, const QueryContext&,
                                const DeliveryContext&) const = 0;
```

Only `SemanticAnalyzer::analyze_search` can construct a search from a
program and predicate. The result owns both analyzed objects and exposes
const accessors. Binding slots and subquery IDs are local to this pair.
Use `search.program()` for ordinary pages after a search. Generation has
no database connection, clock access, write operation or retained state.

The [SQLite generator](../src/query/sqlitegenerator.cpp) performs these steps.

1. Validate signed delivery coordinates and page size. Allocate numbered
   parameters in deterministic traversal order.
2. Read the bounds from W1's `TimeScope`. Reuse the same bound operands in
   the intact main predicate. Expose exact UTC ranges at every event source
   for constant dates. Use local date extraction for dynamic cuts.
   Independent computed bounds and scalar bindings can
   use materialized one-row CTEs. Reuse one parameter for `$NOW`.
3. Follow resolved slots and collection identities. Name nested selections
   once per source. Generate local predicates, sort keys, limits and scalar
   or row-valued projections as needed. Keep the shared history as range
   conditions on each source so SQLite can plan each access separately.
4. Emit the main selection with optional navigation, strict page position,
   ingestion ordering and limit. The compiler creates no schema objects.

The main filter may repeat an inexpensive time comparison from the explicit
scope. This keeps mixed chains intact while exposing indexed ranges directly.
Equality contributes two inclusive bounds. Every bound applies simultaneously,
with no endpoint arithmetic. A missing upper bound leaves the interval open.
A NULL required endpoint or contradictory bounds select no events.

For [calendar comparisons](weaveql-temporal-semantics.md), the generator
validates the signed minute offset and resolves combined date-time literals before folding
expressions. Constant date equality uses two midnight cuts 86,400 seconds apart,
inclusive below and exclusive above. A recurring time of day remains a
filter. The context supplies the same offset to all nested selections.

## Statement, values and ownership

`GeneratedQuery` owns its SQL string and `std::vector<Value>`, including
copies of strings and blobs. It can outlive the program and contexts.
Parameter `?1` corresponds to element zero. Every slot through the vector
size occurs in the statement. A repeated numbered parameter is bound once.
Presence, COUNT and EXISTS can omit element computations entirely, so
unused literals receive no slot. Only compiler aliases and schema names appear as identifiers.

| Logical value | SQLite binding |
| --- | --- |
| NULL | SQL NULL |
| Boolean, integer, [severity](adr/0009-ascending-severity-codes.md) | INTEGER with Boolean 0/1 and public severity 0 through 7 |
| Timestamp, duration | INTEGER signed nanoseconds, with distinct C++ alternatives |
| Date | INTEGER Gregorian days relative to 1970-01-01 |
| TimeOfDay | INTEGER nanoseconds since local midnight |
| LocalDateTime | Resolve before binding as a Timestamp |
| Real | Finite double |
| Text | UTF-8 TEXT with byte length, including embedded zeros |
| Binary | BLOB with byte length, including zero-length BLOB |
| UUID | 16-byte BLOB, high and low halves in big-endian order |
| Ingestion coordinates and limits | Signed INTEGER |

The generator target `logweaver_query` uses no SQLite headers. The
`LOGWEAVER_BUILD_SQLITE_QUERY` option builds the separate
`logweaver_query_sqlite` adapter, defaulting to the daemon option. It can
be enabled independently. On each reader connection, call
[`register_sqlite_functions`](../src/query/sqlitefunctions.hpp) before
preparing SQL. Bind each slot with `bind_sqlite_value(stmt, i + 1, parameters[i])`.
Both functions return SQLite status codes. The binding helper asks SQLite
to copy nonempty byte sequences. Empty blobs use a zero-length zeroblob.
Check all return codes and keep the statement alive while reading its rows.

### Result layout

Positions below are one-based. SQLite column APIs use zero-based indexes.
The [19 logical fields](../openspec/specs/weaveql-types/spec.md) append
utc_offset and derived local_time to the original 17. Timestamp expressions
carry an optional source minutes expression through reductions, lists,
tuples and chains. Only calendar projections consume it. Sorting and instant
comparisons use the unshifted value. The outer result has two INTEGER columns,
`ingestion_id` and `utc_ns`, for both program and navigation execution.
Read both from the same row. Only the ID determines retrieval order.
The projection leaves nested queries unchanged. A predicate may still depend on text,
binary content or source time. See [ADR 0027](adr/0027-event-index-timestamps.md).

### Ordered event lookup

Only [get_events](weaveql-query-execution.md#lookups-and-ranges) uses
the [event layout](../src/query/sqlitelayout.hpp) below. It binds distinct
IDs to a bounded VALUES relation. For two distinct positions the SQL is

```sql
WITH requested(position,id) AS (VALUES (0, ?1), (1, ?2))
SELECT m.storage_id, m.counter, m.record_crc, m.ring,
       m.received_ns, m.time_base, m.monotonic_ns, m.utc_ns,
       m.hostname, m.process, m.pid, m.tid, m.severity,
       m.tag, m.message, m.format, length(m.blob) AS attachment_size,
       m.utc_offset_minutes, m.ingestion_id, r.position
FROM requested AS r LEFT JOIN events AS m ON m.ingestion_id = r.id
```

The ordinal is local to the group. Direct placement in C++ preserves
the caller's order regardless of SQLite row order. A NULL joined ID
denotes absence. Expand duplicate positions with shared immutable data.
The join needs no payload sort. A separate range read delivers content.

| Positions | Physical columns |
| --- | --- |
| 1–4 | storage_id, counter, record_crc, ring |
| 5–8 | received_ns, time_base, monotonic_ns, utc_ns |
| 9–12 | hostname, process, pid, tid |
| 13–17 | severity, tag, message, format, attachment_size |
| 18 | utc_offset_minutes (nullable) |
| 19 | ingestion_id, nullable for an absent row |
| 20 | position, zero-based group ordinal |

`(storage_id, counter)` identifies the source event. Logical `time` means
occurrence time in `utc_ns`. The [ingestion coordinate](adr/0007-database-local-event-ingestion-sequence.md)
belongs to one database history and remains inaccessible as a WeaveQL field.

## Paging examples

For the example above, the main predicate is conceptually `time >= 0ns`
with an absolute timestamp at the Unix epoch. The generated statement,
reformatted for reading, is

```sql
SELECT m.ingestion_id, m.utc_ns
FROM events AS m
WHERE m.ingestion_id <= ?1 AND m.utc_ns >= ?2
  AND m.ingestion_id > ?3 AND ((m.utc_ns >= ?2))
ORDER BY m.ingestion_id ASC LIMIT ?4
```

| Slot | Type and value | Purpose |
| --- | --- | --- |
| ?1 | integer 8 | Historical watermark H |
| ?2 | timestamp 0 | Inclusive lower bound used twice |
| ?3 | integer 3 | Exclusive start P |
| ?4 | integer 2 | Page size |

This returns IDs 4 and 5 in the uninterrupted fixture. If ID 4 expires,
the same page instead starts at 5. Omit P for the first page. For a backward
page from 6, use `HistoricalPage{8, 6, Direction::descending}` and limit 2.
The generated position becomes `m.ingestion_id < ?3` and ordering becomes
`DESC`, returning 5 then 4. Resume from the last delivered ID. Keep H and
the original execution time and offset fixed. A watermark cannot prevent retention.

For an incremental request `IncrementalPage{3, 7, 5}` with limit 2, the
same ascending SQL uses U = 7 in slot 1 and C = 5 in slot 3. It returns
6 and 7. On the first page C is absent and slot 3 receives L = 3. Nested
queries see all applicable history through U, including events at or below
L. A newly arrived event can qualify even with an older occurrence timestamp.
Changing a nested result cannot replay previously delivered candidates.

The executor samples the clock only when starting an independent query.
Historical pages, navigation, retries and every later incremental interval
all reuse the original NOW. It reads H or a new U inside the transaction
that returns the first chunk. With effective chunk count N, the executor
requests N+1 rows and resumes from the last delivered match. Retain U until
exhaustion. Only then can the caller accept U, including when there were
no matches. Keep the historical cursor independent of this progress.

### Navigation without changing history

```cpp
auto search = SemanticAnalyzer::analyze_search(
    input, op(Opcode::greater_equal, Field::severity, NamedConstant{"error"}));
auto hit = generator.generate(search, clock, {HistoricalPage{8, 2}, 1});
auto neighbors = generator.generate(search.program(), clock,
    {HistoricalPage{8, 3}, 3});
```

The first query adds `AND ((m.severity >= ?4))`, with typed severity
`Severity::error` (4) and `LIMIT ?5` (1). It finds ID 5. The second
returns 4, 5 and 6. Navigation inherits program bindings and time scope.
Its own time comparisons can narrow the search without affecting primary
subqueries. It needs no separate lower bound. The [viewer design](viewer-navigation.md)
describes how a future caller might use these operations.

## Expression semantics

- Predicates accept true. False and unknown fail a WHERE filter. SQL
  three-valued Boolean logic and row comparisons apply. A chain is the
  conjunction of adjacent comparisons. Calculated interior operands use
  local aliases in a single-row subquery. Aligned field collections share
  one row alias. The membership candidate source is independent.
- Integer and temporal arithmetic retain signed 64-bit precision. If
  SQLite promotes an overflowing integer result to REAL, the integer
  guard discards it before any conversion. Negating INT64_MIN and its
  integer absolute value yield NULL. Division is real, including duration
  ratios. Zero divisors produce NULL. Integer remainder truncates the
  quotient toward zero. Domain failures and nonfinite scalar arithmetic
  yield NULL. W1 now records this possibility on the affected results.
- Integer floor, ceiling and rounding preserve the integer exactly.
  Real ROUND follows SQLite, including ties away from zero and negative
  precision treated as zero. NULL precision propagates. No temporal,
  severity or Boolean type gains an implicit numeric conversion.
- Text uses BINARY ordering and equality. Binary values compare by bytes.
  Text length and substring count UTF-8 code points including NUL.
  Positions are one-based. Start below one, past the end or negative
  length gives empty text. Omitted length takes the suffix. Blob length
  counts bytes. Use core SQLite ASCII lower/upper and space-only trim.
  No Unicode normalization, localized folding or grapheme processing.
- Contains, prefix and suffix tests are literal and case-sensitive by default.
  Empty needles match non-NULL text. LIKE defaults to case-sensitive matching, with `%`
  for zero or more characters and `_` for one. There is no escape syntax.
  Concatenation and text functions propagate NULL. Postfix NOCASE folds only
  the participating text leaves through SQLite lower(), including membership.

### Exact numeric comparisons

[ADR 0012](adr/0012-exact-mixed-numeric-comparisons.md) separates
comparison from arithmetic. A mixed pair compares the exact signed
64-bit integer with the value already represented by the finite double.
There is no tolerance, decimal rounding or attempt to recover source text.
For example, integer 9007199254740993 is greater than real 9007199254740992.0.
The same ordering applies in a tuple, on a chain edge and in a subquery.

The analyzer's common numeric type describes compatibility and the kind
of a later arithmetic result. A mixed list can have logical element type
real while its individual SQLite cells remain INTEGER or REAL. The
[adapter](../src/query/sqlitefunctions.cpp) binds these with
`sqlite3_bind_int64` and `sqlite3_bind_double`. SQL projections preserve
the original numeric leaves in VALUES tables, event collections and
bindings. SQLite compares them directly, including through IN subqueries.
Its native comparisons suffice for the tested configurations.

FIRST, LAST, SINGLE, MIN and MAX preserve the selected value. For example,
FIRST of `[9007199254740993, 1.5]` still compares equal to integer
9007199254740993. Adding zero to that logically real result performs
double arithmetic and can return 9007199254740992.0. For a real binary
calculation, converting one operand to REAL before the operation ensures
SQLite uses floating-point arithmetic even if both physical inputs are
integers. Real negation and absolute value also convert before calculation.
SUM and AVG over logically real elements convert each contributing value
at the aggregate input. Integer SUM retains its overflow error. The
existing exact temporal operations and static compatibility checks remain
in force. See the [boundary tests](weaveql-sql-verification.md#w22-exact-mixed-numeric-comparisons).

### Recursive tuples

The compiler shares W1's recursive type unification with analysis.
Each comparison uses the common type of its two operands. Chain edges
can have different types even when they share an interior NULL. Membership
unifies the probe with the sequence element type. The shared layout keeps
the original numeric values. Temporal values and severity retain their
original integer representations.

Each tuple begins with a presence column holding 1 or NULL, followed by
the representations of its elements. The empty tuple has only its presence
column. An absent pair in a pair-valued position occupies three NULLs.
A present pair of NULLs occupies `(1, NULL, NULL)`. Thus FIRST of
`[NULL, (NULL, NULL)]` is absent and LAST is present. A containing tuple
can be present even when one of its own tuple components is absent.
Events use non-null storage_id for presence. The last two logical fields may be NULL.

SQL row equality can still establish a mismatch from a known component.
For example, `((1, 2), 3) = (NULL, 3)` is unknown and
`((1, 2), 3) = (NULL, 4)` is false. Ordered comparisons stop at the first
decisive or unknown position. For extrema, skip a missing outer tuple
and sort a missing inner tuple before a present one in ascending order.
The same keys select all components of a reduced tuple.

### Collections

Nested selections order by their own keys with **ascending ingestion ID**
as final tie-breaker and default order. A logical limit, including zero,
applies before projecting fields. FIRST and LAST explicitly order their
input, reversing all directions for LAST. The delivery limit never enters
a nested query. For fields of FIRST or LAST of a nested event query, a
one-row CTE shares the chosen endpoint across references to the same source
and direction. Its scalar field projections yield NULL on an empty input.

W3.1 collects field references while compiling the main and navigation
predicates, including dependencies reached through bindings. It renders
each common table expression (CTE) once all references are known. The
nested source supplies ingestion ID, order keys and the union of fields
its consumers need. The FIRST and LAST endpoints each retain only their
own distinct requested columns. A field used only in a local predicate
can be read directly from the event table. COUNT, EXISTS and tuple
presence do not request the values of unused components.

For example, `FIRST($events).pid` needs only ingestion ID and PID for
default ordering. For the byte length of a selected attachment, the source
can expose `length(blob) AS attachment_size` instead of carrying the BLOB.
The same applies when the binary field collection is reduced first.
Binary equality and ordering still have access to the bytes. These are
internal SQL choices. W1 still types the selection as complete events.

SINGLE consumes up to two positions of the already limited source. This
distinguishes zero, one and many and keeps the size calculation below the
aggregate. Its inner `SELECT *` sees the narrowed source. The other local
wildcard over explicit VALUES sees only the ordinal and constructed
components. See the [measured plans](weaveql-sql-verification.md#w31-nested-event-fields).

Explicit list tables use a local VALUES expression with named columns
and an ordinal. Ordering uses that ordinal even for duplicate values.
The local scope permits references to the current event. An empty table
uses an unreachable row with the correct number of columns.

| Operation | Runtime rule |
| --- | --- |
| COUNT, EXISTS | Count positions including NULL, or test for any position. Empty yields zero or false. |
| SUM, AVG | Ignore NULL, return NULL without contributing values. Integer SUM retains SQLite's overflow error. AVG is real. |
| MIN, MAX | Skip absent values. Order by value, lexicographically for tuples, with SQLite NULL component ordering. Empty yields NULL. |
| FIRST, LAST | Return the value at the specified end, including NULL. Empty yields NULL. |
| SINGLE | Return the sole position only when the count equals one. Duplicates count separately. Otherwise NULL. |
| IN, NOT IN | SQL equality and unknown propagation. Empty candidates give false and true respectively, even for a NULL probe. |
| LENGTH of a list | Count positions. A NULL list has NULL length. |

A NULL list has no positions for reductions. Membership in a NULL list
is unknown. The distinction between an absent tuple and a present tuple
of NULLs is retained for presence checks. Order and limits are logical
properties even when SQLite inlines a CTE or prunes unused columns.

## SQLite capabilities and errors

The [SQLite v5 layout](sqlite-performance.md) supports ordered time and
severity searches through `events_cover`. SQLite chooses the access path.
The UTC index also carries the integer rowid. On backward continuation
the outer upper bound is `min(H, P - 1)`. Since 0 ≤ P ≤ H, subtraction
cannot underflow and the result is exactly the integer interval below P.
A zero position yields no positive ID. Nested sources retain H, including
matches above P. All shared bounds and original predicates remain in force.

Use the project's schema 5 SQLite configuration with STRICT tables
(SQLite 3.37 or later), CTEs, row values and core text functions. No
optional SQLite math extension is required. The helpers in
[sqlitefunctions.cpp](../src/query/sqlitefunctions.cpp) propagate NULL.
All helpers use `SQLITE_DETERMINISTIC`. Calendar helpers take the same
bound integer offset in minutes for every row. The integer guard accepts
only SQLite INTEGER and returns INTEGER. The real guard and math functions
accept numeric arguments and return REAL. Length accepts TEXT and returns
INTEGER. Substring takes TEXT, an INTEGER start and optional INTEGER length
and returns TEXT. LIKE takes two TEXT values and returns INTEGER 0 or 1.

| Helpers | Reason and result |
| --- | --- |
| lw_date, lw_tod | Map a signed UTC nanosecond and a numeric offset to a day number or wall-clock nanoseconds. |
| lw_integer, lw_real | Inspect an integer result once without lossy conversion, or keep a finite real. Invalid results give NULL. |
| lw_floor, lw_ceil, lw_sqrt, lw_power | Supply portable real math on builds without optional functions. Invalid domains give NULL. |
| lw_xor, lw_shift_count | Integer XOR and validation of shift counts 0 through 63. |
| lw_length, lw_substring, lw_like | Preserve text after embedded NUL and consistent UTF-8 positions and pattern semantics. Return integer, text and Boolean respectively. |

Semantic errors stay in the W1 analyzer. `GenerationError` distinguishes
invalid delivery, unsupported operation or shape, unrepresentable parameter
or limit, backend limits, inconsistent analyzed input and temporal errors
such as invalid offsets or unrepresentable timestamp literals. Supply nonnegative
watermarks, P in [0,H], L ≤ C ≤ U and a positive main page size. Zero is
a valid watermark. All SQL limits must fit INT64_MAX.

This backend caps numbered parameters at 32,766. VALUES tables avoid the
compound SELECT term limit. A connection may have lower limits. SQL length,
expression depth, column count, value size and parser stack limits are
checked by SQLite at prepare, bind or step time. Generation has no live
connection from which to read them. Prefer splitting retrievals at
delivery boundaries over silently truncating a predicate.

A list constructed separately for every event and then selected as a
single dynamic list by a reduction has no native SQLite cell representation.
The backend reports `unsupported_shape` when it would need to reconstruct
that nested sequence. Ordinary recursive tuples do not require list-valued
cells. Explicit nested lists whose positions are known at compilation
can still be selected. A future implementation could represent dynamic
sequences by source identity and element ordinal in a relation within the
same statement, with separate presence information for NULL and empty lists.
See [verification and remaining work](weaveql-sql-verification.md#w21-follow-up).

A later dialect can implement `SqlGenerator` with its own placeholder,
type adaptation and runtime support. It must preserve the same result
layout, scopes and delivery rules. No dialect syntax belongs in the IR.
