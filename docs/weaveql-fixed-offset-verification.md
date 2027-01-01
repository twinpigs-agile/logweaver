# W3.3 verification of fixed UTC offsets

[ADR 0015](adr/0015-fixed-utc-offsets-for-weaveql-calendar-operations.md) records the author's
approval and partial replacement of [ADR 0014](adr/0014-calendar-types-and-timezone-aware-temporal-comparisons.md).
The previous [W3.2 results](weaveql-temporal-verification.md) are historical.
[Calendar semantics](weaveql-temporal-semantics.md) describes the current model.

## Interface and conversion

`InitialRequest{100, Direction::ascending, 120}` establishes UTC+02:00.
`InitialRequest{100}` defaults to zero. The reader samples NOW and the
ingestion watermark at startup. The original offset travels by value in
`part.start.origin.clock.utc_offset_minutes`. For standalone generation
use `QueryContext{timestamp, 120}`. Both interfaces accept signed integer
minutes in [−1439, +1439]. The caller chooses the number once. Neither
input accepts a zone name.

Analysis rejects invalid explicit offsets. Generation checks the execution
offset even for an explicitly offset literal. Both have an `invalid_offset`
diagnostic at their respective layers. An instant outside the signed range
reports `timestamp_out_of_range`. Recovery tests checked autocommit,
absence of statements and transactions and a subsequent valid read.

At +60 on 1 December 2026, local 14:30 resolves to 13:30 UTC. A literal
with Z resolves to 14:30 UTC. One with +02:00 resolves to 12:30 UTC and
projects back to 13:30 with the query's offset. At +345, 18:15 UTC on
28 February 2026 is midnight on 1 March. At +60, 11:00 UTC is noon
throughout the year, including March and October.

## SQL and plans

The MinGW Debug fixture selected 1 December 2026 at +120. Its UTC interval
is [2026-11-30 22:00, 2026-12-01 22:00). Both the date predicate and
the independently specified UTC range returned event IDs 2, 3 and 4.
The emitted WHERE clause repeats the shared scope in the complete predicate
using the same parameter slots.

```sql
WHERE m.ingestion_id <= ?1 AND m.utc_ns >= ?2 AND m.utc_ns < ?3
  AND ((m.utc_ns >= ?2 AND m.utc_ns < ?3))
ORDER BY m.ingestion_id ASC LIMIT ?4
```

The four parameters were 8, 1796076000000000000, 1796162400000000000 and
20. Adding the first half-hour filter returned only ID 2.

```sql
WHERE m.ingestion_id <= ?1 AND m.utc_ns >= ?2 AND m.utc_ns < ?3
  AND (((m.utc_ns >= ?2 AND m.utc_ns < ?3) AND (lw_tod(m.utc_ns, ?5) < ?4)))
ORDER BY m.ingestion_id ASC LIMIT ?6
```

Here slot 4 holds 1800000000000 wall-clock nanoseconds, slot 5 holds
120 minutes as INTEGER and slot 6 holds 20. Tests verified contiguous
referenced slots, deterministic generation and typed values.

Both plans used `SEARCH m USING INDEX events_utc_ns (utc_ns>? AND utc_ns<?)`
and a temporary B-tree for ingestion ordering. A local midnight equality
used `events_utc_ns (utc_ns=?)`. Ordered nested FIRST used the range index
on both event sources. Its materialized endpoint selected only utc_ns.
Tests record plans without requiring every SQLite build to choose that index.

## Functional results

All calendar database tests use the C++ IR, synthetic events and isolated
temporary SQLite databases. Counts refer to distinct GoogleTest cases
within one complete configuration. Cases include multiple assertions.

| Group | Cases | Verified behavior |
| --- | ---: | --- |
| W33-A | 1 | Omitted and explicit zero return the same complete event |
| W33-B | 2 | Positive, negative, half-hour, quarter-hour and ±1439 conversions, invalid literal offsets |
| W33-C | 2 | Reusable local programs, explicit UTC, both signs, projection after explicit resolution and fractional nanoseconds |
| W33-D | 2 | Leap and ordinary years, month and year crossings, both UTC date directions, 86,400-second days and inherited scope |
| W33-E | 1 | Two recurring days, both chain directions, midnight crossing and nanosecond edges |
| W33-F | 1 | January, March, June, July, October and December with identical +60 rules and exact duration subtraction |
| W33-G | 2 | Both signed endpoints and neighbors at ±1439, pre-epoch floor, remote dates, invalid execution offsets, diagnostics and cleanup |
| W33-H | 1 | Original NOW and offset across chunks, pages, both search directions, retry, partial and later increments, an independent query, retention and attachments |
| W33-I | 1 | Bound parameters, SQL ranges, matching absolute selection, plans and nested projection |
| W33-J | 112 | W1 (43), W2 (15), W2.1 (13), W2.2 (7), W3 (19), W3.1 (8) and seven retained W3.2 cases |

The 13 W33 cases and 112 regression cases total 125 WeaveQL tests.
Six W3.2 cases are unchanged. The seventh retains its signed-limit and
arithmetic checks with numeric offsets. Scenarios that depended on
historical rules were replaced with fixed-offset checks.
The Linux Debug calendar subset passed all 20 cases again with each of
`TZ=UTC0` and `TZ=EST5`.

## Builds and regression

| Configuration | Passed / total |
| --- | ---: |
| Windows x64 MinGW GCC 15.2 Debug | 476 / 476 |
| Windows x64 MinGW GCC 15.2 Release | 476 / 476 |
| Windows x86 MSVC 19.51 Release, existing configuration without SQLite | 286 / 286 |
| Windows x86 MSVC 19.51 Release, additional full configuration with SQLite | 476 / 476 |
| Linux x64 GCC 13.3 Debug under WSL | 481 / 481 |
| Linux x64 GCC 13.3 Release under WSL | 481 / 481 |
| Linux x64 GCC 13.3 Debug ASan | 481 / 481 |
| Linux x64 GCC 13.3 Debug UBSan | 481 / 481 |

Every requested configuration was available. No failures, skips or
sanitizer diagnostics were observed. The two x86 configurations overlap.
The additional one reused the local x86 SQLite 3.53.4 build from W3.2.
The ordinary Windows Release targets built with testing disabled. Ninja
rules confirmed that sanitizer flags occur only in the corresponding
builds and that fault injection and storage testing remain confined to
the dedicated test targets in Release test builds.

## Complexity and compatibility

Counts use physical lines including blanks and comments in the same
17 production files under `src/query/`. The baseline is the uncommitted
W3.2 working tree preserved in its review bundles. HEAD predates W3.2.

| Source set | W3.2 | W3.3 | Change |
| --- | ---: | ---: | ---: |
| Six implementation files | 2488 | 2396 | −92 |
| Eleven headers | 821 | 818 | −3 |
| Total | 3309 | 3214 | −95 |
| Calendar implementation and header, included above | 194 | 120 | −74 |

A day cut now uses one integer subtraction and range checks. Projection
uses floor seconds and a retained fractional remainder, avoiding direct
addition in signed nanoseconds. The code no longer walks transition periods,
resolves named zones, consults a timezone database or caches zone objects
in SQLite. Both projection functions are deterministic. The obsolete
regional diagnostic codes were removed. Review of CMake showed no
zone-specific options or libraries to remove. The Linux Debug archives
had no named-zone or host-timezone lookup symbols.

Client API and ABI declarations, storage format 7, SQLite schema 3 and
daemon sources are unchanged. The source comparison and regression tests
cover the affected boundaries. No separate binary ABI comparison was run.
The previous W3.2 archive and verification reports are intact. The four
affected OpenSpec capabilities are IR, operations, SQL and execution.
No ADR awaits acceptance.

## Limitations

A single offset cannot reconstruct historical regional clock changes.
The future viewer may choose an initial offset and must start a new query
to change it. No viewer, operating system integration, transport or parser
was added. Calculated per-event expressions may still require component
functions. Only constant calendar boundaries are guaranteed a direct UTC
comparison when representable. Actual planner decisions depend on SQLite.

## File inventory

Paths are relative to the repository root. W3.3 changes 26 existing files
and adds 10. The combined working tree has 53 pending paths.

### Modified during W3.3

```text
README.md
docs/README.md
docs/adr/0014-calendar-types-and-timezone-aware-temporal-comparisons.md
docs/adr/README.md
docs/viewer-design.md
docs/viewer-navigation.md
docs/weaveql-query-execution.md
docs/weaveql-sql-generation.md
docs/weaveql-temporal-semantics.md
openspec/specs/weaveql-execution/spec.md
openspec/specs/weaveql-ir/spec.md
openspec/specs/weaveql-operations/spec.md
openspec/specs/weaveql-sql/spec.md
src/query/calendar.cpp
src/query/calendar.hpp
src/query/context.hpp
src/query/executor.hpp
src/query/semantic.cpp
src/query/sql.hpp
src/query/sqliteexecutor.cpp
src/query/sqlitefunctions.cpp
src/query/sqlitegenerator.cpp
src/query/types.hpp
tests/query/test_execution.cpp
tests/query/test_semantic.cpp
tests/query/test_sql.cpp
```

### Added during W3.3

```text
docs/adr/0015-fixed-utc-offsets-for-weaveql-calendar-operations.md
docs/weaveql-fixed-offset-verification.md
openspec/changes/archive/2027-01-01-use-fixed-weaveql-utc-offsets/.openspec.yaml
openspec/changes/archive/2027-01-01-use-fixed-weaveql-utc-offsets/design.md
openspec/changes/archive/2027-01-01-use-fixed-weaveql-utc-offsets/proposal.md
openspec/changes/archive/2027-01-01-use-fixed-weaveql-utc-offsets/specs/weaveql-execution/spec.md
openspec/changes/archive/2027-01-01-use-fixed-weaveql-utc-offsets/specs/weaveql-ir/spec.md
openspec/changes/archive/2027-01-01-use-fixed-weaveql-utc-offsets/specs/weaveql-operations/spec.md
openspec/changes/archive/2027-01-01-use-fixed-weaveql-utc-offsets/specs/weaveql-sql/spec.md
openspec/changes/archive/2027-01-01-use-fixed-weaveql-utc-offsets/tasks.md
```

### Already pending from W3.2 and preserved unchanged

```text
CMakeLists.txt
docs/weaveql-temporal-verification.md
openspec/changes/archive/2027-01-01-add-weaveql-calendar-comparisons/.openspec.yaml
openspec/changes/archive/2027-01-01-add-weaveql-calendar-comparisons/design.md
openspec/changes/archive/2027-01-01-add-weaveql-calendar-comparisons/proposal.md
openspec/changes/archive/2027-01-01-add-weaveql-calendar-comparisons/specs/weaveql-analysis/spec.md
openspec/changes/archive/2027-01-01-add-weaveql-calendar-comparisons/specs/weaveql-execution/spec.md
openspec/changes/archive/2027-01-01-add-weaveql-calendar-comparisons/specs/weaveql-ir/spec.md
openspec/changes/archive/2027-01-01-add-weaveql-calendar-comparisons/specs/weaveql-operations/spec.md
openspec/changes/archive/2027-01-01-add-weaveql-calendar-comparisons/specs/weaveql-sql/spec.md
openspec/changes/archive/2027-01-01-add-weaveql-calendar-comparisons/specs/weaveql-types/spec.md
openspec/changes/archive/2027-01-01-add-weaveql-calendar-comparisons/tasks.md
openspec/specs/weaveql-analysis/spec.md
openspec/specs/weaveql-types/spec.md
src/query/ir.hpp
src/query/operations.cpp
src/query/semantic.hpp
```
