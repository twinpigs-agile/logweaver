# W3.2 verification of calendar comparisons

The [design and examples](weaveql-temporal-semantics.md) describe the C++
implementation. The following observations apply to the tested runtimes.
All database fixtures used local temporary databases and synthetic events.

## 1. Temporal types

Timestamp and Duration retain signed nanoseconds. Date is a validated
Gregorian year, month and day. TimeOfDay counts nanoseconds since local
midnight in [0, 86400000000000). The analyzer rejects invalid dates, 24:00,
leap seconds, bad fractions and invalid offsets.

## 2. C++ interfaces

The [query types](../src/query/types.hpp) and [IR](../src/query/ir.hpp)
expose `Value{Date{2024,2,29}}`, `Value{TimeOfDay::hms(14,30)}` and
`Value{LocalDateTime{day, clock, offset_minutes}}`. Use
`op(Opcode::extract_date, Field::time)` or `op(Opcode::extract_tod, Variable{"NOW"})`.
The analyzer, generator and executor retain their program and search entry
points. No lexer or parser is involved.

## 3. Combined literals

A LocalDateTime has timestamp type. Its optional signed minute offset
distinguishes an unresolved wall clock from an explicit instant. Resolution
occurs before SQL simplification, including a folded IS NOT NULL. The same
summer noon with 7 fractional nanoseconds selected UTC hours 12, 10 and 16
for UTC, Belgrade and New York. Offsets +03:00 and −04:00 always selected
09 and 16 UTC respectively, retaining all 7 ns.

## 4. Caller-owned timezone

`InitialRequest{size, direction, zone}` defaults to UTC when the name is
omitted. `QueryContext{Timestamp, name}` owns the identifier.
`chunk.start.origin.clock` exposes `now` and `timezone()`. Changing the
injected clock after the first chunk did not change the sample or zone.
Tests retried an earlier continuation, crossed a logical page boundary,
searched both ways and continued an increment with a fixed upper ID while
another event arrived. Retention and independent attachment reads remained
effective.

## 5. Runtime timezone support

Standalone C++20 probes used `get_tzdb`, `locate_zone` and both local and
absolute `get_info` calls. Each configuration also ran
`W32_B_RuntimeZonesAndOffsets` and `W32_E_TransitionCuts`. These exercise
the actual query module at runtime, independently of feature macros.

| Platform | Compiler and standard library | Reported database | Zones |
| --- | --- | --- | ---: |
| Windows x64 MinGW | GCC 15.2.0, libstdc++ 20250808 | 2025b | 341 |
| Windows x86 | MSVC 19.51.36260, STL 202604 | 2021a.27 | 478 |
| Linux x64 under WSL | GCC 13.3.0, libstdc++ 20240904 | 2026c | 447 |

On 1 January and 1 July 2026, observed minute offsets were Belgrade
+60/+120, London 0/+60, Jerusalem +120/+180, New York −300/−240 and
Kolkata +330/+330. UTC required no zone lookup. GCC 13 exposed the required
APIs despite an older chrono feature macro. Historical coverage differs
between libraries as described in section 15.

## 6. Comparisons

Each scalar pair, tuple leaf, membership candidate and chain edge uses its
own comparison domain. A timestamp paired with a date or time uses the
corresponding local component. Two timestamps remain absolute. Tests
confirmed strict and inclusive comparisons in both directions, singleton
membership, nested NULLs, exact integer/real comparisons around 2^53,
aligned projections and reductions. Mixed calendar/timestamp lists remain
invalid. Tests distinguish true, false and unknown using positive, negated,
IS NULL and IS NOT NULL predicates.

## 7. Common boundaries

Mandatory direct time and time.date comparisons with independent dates
constrain the common history. Date equality supplies both endpoints.
A mixed chain can have a local lower and absolute upper bound. Time-of-day
alone fails the lower-bound requirement. An exact day predicate handles
non-monotone boundaries. In St John's on 29 October 2006 the first minute
and the later return to the date matched IDs 2 and 4. The nested count
was two, excluding the intervening return to the previous date.

## 8. UTC arithmetic

The 24-hour subtraction test selected the original instant across each
Belgrade transition. Seven elapsed days equal 604,800 seconds. Tests cover
−1 ns, zero, both signed 64-bit endpoints and local extraction in New York
and Kolkata beyond the UTC endpoint dates. One nanosecond beyond either
limit as a literal fails generation. Checked arithmetic beyond either limit
returns NULL.

## 9. Transitions

Expected instants were specified in UTC independently of the conversion
being exercised. Both day ranges are half-open.

| Europe/Belgrade date | From UTC | Until UTC | Hours | Selected IDs |
| --- | --- | --- | ---: | --- |
| 2026-03-29 | 2026-03-28 23:00 | 2026-03-29 22:00 | 23 | 2, 3, 4, 5 |
| 2026-10-25 | 2026-10-24 22:00 | 2026-10-25 23:00 | 25 | 8, 9, 10, 11, 12, 13 |

The recurring 02:00–03:00 interval matched neither spring neighbor and
both autumn occurrences. Explicit offsets selected IDs 9 and 12 for 02:30.
Lord Howe advanced from 01:59:59.999999999 to 02:30 at 15:30 UTC on
3 October 2026. MSVC correctly skipped 30 December 2011 in Pacific/Apia.

## 10. Diagnostics

Gap and fold tests at Belgrade 02:30 returned `nonexistent_local_time`
and `ambiguous_local_time` respectively. The latter recommends an offset.
The execution error retains the specific `generation_code`. An unknown
zone, invalid local instants and out-of-range values left autocommit on,
transaction state NONE and no live statement. Each was followed by an
ordinary successful query. All available runtimes supplied data, so
`timezone_unavailable` for a missing database was reviewed in code only.

## 11. SQL examples

The following fragments come from `W32_I_CalendarPlans`. The main
predicate repeats the shared range with the same slots. The day query
binds horizon 8, UTC nanoseconds 1774738800000000000 and
1774821600000000000, then limit 20.

```sql
WHERE m.ingestion_id <= ?1 AND m.utc_ns >= ?2 AND m.utc_ns < ?3
  AND ((m.utc_ns >= ?2 AND m.utc_ns < ?3))
ORDER BY m.ingestion_id ASC LIMIT ?4
```

Adding the recurring filter gives the following main predicate. Slot 4 is
the 00:30 limit, slot 5 is Europe/Belgrade and slot 6 is the page limit.

```sql
AND (((m.utc_ns >= ?2 AND m.utc_ns < ?3) AND (lw_tod(m.utc_ns, ?5) < ?4)))
```

The local midnight query binds a Timestamp. Repeated generation produced
identical SQL and values. Preparation verified contiguous referenced slots.

## 12. SQLite plans

MinGW Debug EXPLAIN QUERY PLAN produced the following representative
details. The test records plans without prescribing the planner choice.

| Selection | Observed details |
| --- | --- |
| Day, range and day with recurring filter | `SEARCH m USING INDEX events_utc_ns (utc_ns>? AND utc_ns<?)`, temporary B-tree for ingestion order |
| Resolved local midnight | `SEARCH m USING INDEX events_utc_ns (utc_ns=?)` |
| FIRST ordered by time | Range search on m and q2, co-routine q1 and materialized q3 selecting only utc_ns |

The intermediate endpoint SQL omitted message and blob. Repeating the
focused suite after the final build reproduced all six statements and plans.

## 13. Functional results

Counts separate successful tests from explicit skips. No configuration
reported failures. No ASan or UBSan findings appeared.

| Configuration | Passed | Skipped |
| --- | ---: | ---: |
| Windows x64 MinGW Debug | 472 | 1 |
| Windows x64 MinGW Release | 472 | 1 |
| Windows x86 MSVC Release, existing portable suite | 286 | 0 |
| Windows x86 MSVC Release, additional SQLite WeaveQL run | 122 | 0 |
| Linux x64 GCC Debug | 477 | 1 |
| Linux x64 GCC Release | 477 | 1 |
| Linux x64 GCC Debug ASan | 477 | 1 |
| Linux x64 GCC Debug UBSan | 477 | 1 |

The existing x86 configuration disables SQLite. A separate local Release
build used the cached SQLite 3.53.4 amalgamation compiled for x86 and
ran the query tests only. Its totals overlap the portable suite. No
deployment dependency or project preset was added.

| W3.2 group | Full SQLite tests | Checks |
| --- | ---: | --- |
| A | 1 | Literal validation, lists and types |
| B | 2 | Runtime zones, offsets, reuse and precision |
| C | 1 | Date comparisons, bindings and chains |
| D | 1 | Recurrence, working hours, midnight and NOW |
| E | 5 | Cuts, Belgrade, Lord Howe, Apia and St John's |
| F | 2 | Scope, unsupported operations, limits and arithmetic |
| G | 2 | Collections, reductions, tuples and three-valued results |
| H | 2 | Continuations, diagnostics and reader recovery |
| I | 1 | Parameters, projections, event IDs and plans |

The portable run includes one test each from A, B, E and F. In the
SQLite runs, all 17 passed on MSVC and 16 passed on each GCC configuration
with the Apia test skipped. The other 105 query tests passed on each
SQLite configuration, comprising W1 (43), W2 (15), W2.1 (13), W2.2 (7),
W3 (19) and W3.1 (8).

## 14. Compatibility

Only the internal query target gained sources. Public headers, client code,
ABI declarations, ring format 7, schema 3, migration behavior, event
timestamp encoding and delivery coordinates were checked against the
baseline. No separate binary ABI comparison was performed. The full
regressions cover retained history, incremental reads, attachments and
numeric comparisons. The Windows production Release build with testing
disabled contains no test instrumentation. In Release test builds, storage
test and fault-injection defines remain confined to dedicated test targets.
Sanitizer flags were checked on query translation units.

## 15. Limitations

Both libstdc++ versions reported +13 hours on both sides of the historical
Apia transition at 2011-12-30 10:00 UTC. The MSVC runtime and system
`zdump` reported −10 followed by +14. The fixture checks this prerequisite
and skips explicitly when the runtime lacks the expected change. On these
GCC builds, queries around that historical date can return incorrect local
components. No regional overrides or alternate timezone parser were added.
The zone name travels with a continuation, while the host supplies the
rules. Test those rules before deployment. Other platform and database
combinations remain unverified. Complex computed day predicates may
require per-row conversion.

## 16. Architecture and OpenSpec

[ADR 0014](adr/0014-calendar-types-and-timezone-aware-temporal-comparisons.md)
is Accepted with project author approval. The index and successor links
were checked. No decision awaits acceptance. The change
`add-weaveql-calendar-comparisons` updates six capabilities. Strict
validation and comparison of synchronized requirements cover both the
current specifications and archived deltas.

## 17. File inventory

The following paths are relative to the repository root. Braces list each
file sharing a prefix.

| Status | Paths |
| --- | --- |
| Modified | `CMakeLists.txt`, `README.md`, `docs/README.md`, `docs/adr/README.md` |
| Modified | `docs/weaveql-{query-execution,sql-generation}.md` |
| Modified | `src/query/{context,executor,ir,semantic,sql,types}.hpp` |
| Modified | `src/query/{operations,semantic,sqliteexecutor,sqlitefunctions,sqlitegenerator}.cpp` |
| Modified | `tests/query/test_{execution,semantic,sql}.cpp` |
| Modified | `openspec/specs/weaveql-{analysis,execution,ir,operations,sql,types}/spec.md` |
| New | `src/query/calendar.hpp`, `src/query/calendar.cpp` |
| New | `docs/adr/0014-calendar-types-and-timezone-aware-temporal-comparisons.md` |
| New | `docs/weaveql-temporal-semantics.md`, `docs/weaveql-temporal-verification.md` |

The ten new files under
`openspec/changes/archive/2027-01-01-add-weaveql-calendar-comparisons/`
are `.openspec.yaml`, `proposal.md`, `design.md`, `tasks.md` and
`specs/weaveql-{analysis,execution,ir,operations,sql,types}/spec.md`.
Local build artifacts and review bundles stay under the ignored build tree.

## 18. W4 recommendations

Dispatch a digit after `@` to temporal scanning and preserve named severity
constants. Recognize date, time and combined forms before applying the
optional Z or signed offset. Validate fields before narrowing, reject
more than nine fractional digits and right-pad shorter fractions with zeros.
Retain source locations for diagnostics. Emit the existing typed literals,
component operations and comparison chains. Keep local resolution deferred
and test the parser against the C++ fixtures in each execution zone.
