# Calendar types and fixed UTC offsets

[ADR 0015](adr/0015-fixed-utc-offsets-for-weaveql-calendar-operations.md) replaces the regional rules in
[ADR 0014](adr/0014-calendar-types-and-timezone-aware-temporal-comparisons.md).
W3.3 implements C++ expressions, SQL generation and local execution.
The [W4 parser](weaveql-language.md) accepts these literals. The viewer remains future work.

## Original event calendar

Under [ADR 0019](adr/0019-preservation-of-original-event-utc-offsets.md), `utc_offset` exposes signed
source minutes. `local_time` retains the absolute UTC instant with its source
calendar context. If the source minutes are unavailable, both fields yield
NULL. The original `time` remains available. Extracting a calendar value or
comparing with Date or TimeOfDay uses the associated offset exactly once.
Timestamp comparisons and subtraction use absolute values. Arithmetic that
returns a timestamp keeps the operand's projection offset, without trying
to predict a later seasonal change. Source predicates alone cannot establish
the required time scope. See [capture and examples](source-offsets.md).

## Values and literals

| Text input | C++ meaning |
| --- | --- |
| `@2026-12-01` | `Date{2026,12,1}`, a Gregorian day with no time or zone |
| `@14:30` | `TimeOfDay::hms(14,30)`, exactly 14:30:00.000000000 |
| `@14:30:15.123456789` | `TimeOfDay::hms(14,30,15,123456789)` |
| `@2026-12-01T14:30` | `LocalDateTime{{2026,12,1}, TimeOfDay::hms(14,30)}` |
| `@2026-12-01T14:30:15.123456789` | Same calendar combination with the fractional time above |
| `@2026-12-01T14:30:00Z` | Explicit zero offset, or the corresponding absolute `Timestamp` |
| `@2026-12-01T14:30:00+02:00` | Explicit offset of 120 minutes, resolving to 12:30 UTC |
| `@error` | `NamedConstant{"error"}` |
| `$NOW` | `Variable{"NOW"}`, the original execution timestamp |
| `1d`, `1w` | `Duration` of 86,400 or 604,800 seconds respectively |

[Value](../src/query/ir.hpp) distinguishes these literal representations.
[Date](../src/query/types.hpp) uses an integer year and unsigned month and
day. Analysis checks the original fields before narrowing to chrono types,
then uses `year_month_day::ok()` in the range −32767 through 32767. A day
such as 2024-02-29 is valid. 2025-02-29 and 2026-04-31 are invalid.
`TimeOfDay::ns` counts from zero through 86,399,999,999,999. Omitted
components are zero. Invalid components passed to `hms` produce a negative
sentinel rejected at analysis, including 24:00 and leap seconds.

`LocalDateTime` combines these fields and an optional signed offset in
minutes (−1439 through +1439). Its logical type is Timestamp. An absent
offset defers resolution to the execution context. A present offset,
including zero, fixes the instant. Both offsets use the same range.

## One execution offset for the logical query

Use signed minutes east of UTC. The default is zero. UTC−05:00 is −300,
UTC+05:30 is +330 and UTC+05:45 is +345. With instant T, fixed execution
offset O, local timestamp L and optional explicit offset E, apply these rules.

- Project T from time or an ordinary timestamp to calendar components using T + O. For local_time use its stored minutes instead of O.
- Resolve L without an offset using L − O.
- Resolve L with E using L − E. Project that result using O.

For example, the same date and clock fields give the following results
with O = +60.

| W4 literal | Instant on 1 December 2026 | Projected time |
| --- | --- | --- |
| `@2026-12-01T14:30` | 13:30 UTC | 14:30 |
| `@2026-12-01T14:30Z` | 14:30 UTC | 15:30 |
| `@2026-12-01T14:30+02:00` | 12:30 UTC | 13:30 |

A query for noon at +60 matches 11:00 UTC on every date, including
29 March and 25 October 2026. There are no seasonal adjustments,
gaps, repeated hours or skipped dates. Historical civil clocks in a
particular region can differ. To inspect another offset, start a new query.

## Comparing and calculating

All six comparisons apply symmetrically. W4 can use either `!=` or `<>`
for inequality. Each entry shows the comparison domain.

| Left / right | Timestamp | Date | TimeOfDay | Duration |
| --- | --- | --- | --- | --- |
| Timestamp | Absolute instant | Local date | Local time | Invalid |
| Date | Local date | Gregorian day | Invalid | Invalid |
| TimeOfDay | Local time | Invalid | Wall-clock ns | Invalid |
| Duration | Invalid | Invalid | Invalid | Elapsed ns |

Calendar operands have no implicit conversion to numbers, severity or text.
Resolve each chain edge independently, keeping one direction. In
`@2026-12-01 <= time < $NOW`, the lower edge compares local dates and the
upper edge compares absolute instants. `@18:00 > time >= @09:00` compares
local times on both edges. A time-of-day literal has no implicit date.

`IN` and `NOT IN` apply the same comparison to aligned candidate leaves,
including nested tuples. A singleton and scalar equality agree. Three-valued
NULL behavior and [exact numeric comparisons](adr/0012-exact-mixed-numeric-comparisons.md)
still apply. Building a list requires a common element type. A list mixing
dates with timestamps is invalid even though a timestamp can match a date.

`op(Opcode::extract_date, expression)` and `op(Opcode::extract_tod, expression)`
project timestamps to Date and TimeOfDay. They preserve NULL, source alignment
and aliases, including `time.date`, `$NOW.tod`, `FIRST($events).time.date`
and `$events.time.tod`. FIRST, LAST and SINGLE can yield NULL. MIN and MAX
order the projected values in their own domains. Earliest local time of day
can come from a later event.

| Arithmetic | Result |
| --- | --- |
| Timestamp + Duration, Duration + Timestamp, Timestamp − Duration | Timestamp |
| Timestamp − Timestamp | Duration |
| Duration + Duration, Duration − Duration, −Duration | Duration |
| Duration × Integer, Integer × Duration | Duration |
| Duration / Duration | Real |
| Arithmetic involving Date or TimeOfDay | Type error |

Timestamps are signed 64-bit Unix nanoseconds. Durations are signed elapsed
nanoseconds. UTC arithmetic retains checked overflow and NULL propagation.
Subtracting one day moves back 86,400 seconds at every offset. A bad
literal is a diagnostic. An arithmetic result that overflows at runtime
is NULL.

## Choosing the history and the recurring filter

| Selection | Illustrative W4 predicate |
| --- | --- |
| All of 1 December | `time = @2026-12-01` |
| December | `@2026-12-01 <= time < @2027-01-01` |
| Seven elapsed days ending at the original sample | `$NOW - 7d <= time < $NOW` |
| First half hour on applicable days | `time >= $NOW - 7d AND @00:00 <= time < @00:30` |
| Working hours | `time >= $NOW - 7d AND @09:00 <= time < @18:00` |
| Across midnight | `time >= $NOW - 7d AND (time >= @23:00 OR time < @06:00)` |
| Before the original local clock time | `time >= $NOW - 7d AND time.tod < $NOW.tod` |
| Historical noon at UTC+01:00 | `@2026-01-01 <= time < @2027-01-01 AND time = @12:00` |
| Explicit absolute range | `@2026-12-01T14:30+02:00 <= time < @2026-12-01T14:30Z` |

An open upper bound stays open for subsequent increments. Only mandatory
top-level conjuncts, including individual comparison chain edges, contribute
to common scope. Direct current `time` and `time.date` can use independent
dates or timestamp expressions, including aliases. Date equality constrains
both ends. A recurring time, another field, a transformed event timestamp or
a bound dependent on an event selection cannot supply the required lower
bound. Analysis preserves the complete predicate. Nested sources inherit
the same bounds and may narrow them. Navigation adds a filter to the primary
scope without requiring another lower bound.

## Calendar boundaries and SQLite

Let B(D) be Gregorian midnight on D minus O. Let N be the following date.
Every local day lasts exactly 86,400 seconds. At +120, 1 December 2026
covers the UTC interval from 30 November at 22:00 inclusive to 1 December
at 22:00 exclusive.

| Predicate | UTC test |
| --- | --- |
| time = D | B(D) ≤ time < B(N) |
| time != D | Complement of that interval |
| time < D | time < B(D) |
| time <= D | time < B(N) |
| time > D | time ≥ B(N) |
| time >= D | time ≥ B(D) |

[Calendar conversion](../src/query/calendar.cpp) splits nanoseconds into
floor seconds and a nonnegative fraction before applying the offset.
Flooring again to days gives the local date even for negative inputs.
For example, −1 ns at offset zero belongs to 31 December 1969 at
23:59:59.999999999. The seconds representation also lets a projection
cross a signed nanosecond limit. Resolving a literal checks the final
instant after subtracting its offset. A day cut outside the representable
range becomes an always-true or always-false condition on the non-null
event timestamp.

The [SQLite compiler](weaveql-sql-generation.md) binds dates as INTEGER
day numbers relative to 1970-01-01 and times as INTEGER wall-clock
nanoseconds. It resolves combined literals before simplifying expressions.
Constant date equality generates `utc_ns >= ?2 AND utc_ns < ?3` with the
horizon in slot 1. Literal dates, aliases and direct NOW components reuse
UTC cuts. Dynamic date expressions may use `lw_date`. Recurring comparisons
use `lw_tod`. Both helpers take a timestamp and the shared INTEGER offset
in minutes. They propagate NULL and are deterministic. Neither performs
floating-point date calculations, external lookups or extra SQL queries.

## Executing through the C++ API

With a [reader](weaveql-query-execution.md) and the internal query namespace
in scope, one analyzed program can be reused across offsets.

```cpp
using enum Opcode;
const auto input = SemanticAnalyzer::analyze({.query = {
    op(logical_and, op(equal, Field::time, Value{Date{2026, 12, 1}}),
       op(less, Field::time, Value{TimeOfDay::hms(0, 30)}))}});
auto part = reader.execute(input, InitialRequest{100, Direction::ascending, 120});
const auto origin = part.start.origin;
if (part.next)
    part = reader.execute(input, *part.next);
auto history = reader.execute(input, HistoryRequest{origin, 20, {}, Direction::descending});
auto update = reader.execute(input, IncrementRequest{origin, 20, origin.history});
auto independent = reader.execute(input, InitialRequest{100}); // UTC
```

The original `QueryContext` stores T in `now` and O in `utc_offset_minutes`.
`QueryContext{timestamp}` defaults to UTC. `QueryContext{timestamp, 120}`
selects UTC+02:00. Keep the origin and returned page coordinates for
retries, navigation and partial intervals. Advance an incremental
acknowledgement only after completing the interval. A new initial request
samples T again and can choose a different O.

The [future viewer](viewer-design.md) may obtain the user's current offset
at query start or accept an explicit choice. The C++ executor takes only
the supplied numeric value and the existing clock sample. It never reads
operating system timezone settings or a timezone database.

## Diagnostics

Semantic analysis reports `invalid_date`, `invalid_time_of_day`, literal
`invalid_offset` or `type_mismatch`. Generation reports `invalid_offset`
for execution offsets outside [−1439, +1439] and `timestamp_out_of_range`
for unrepresentable instants. The executor preserves the specific generation
code and releases the transaction. See [W3.3 verification](weaveql-fixed-offset-verification.md)
for tests and plans. The [W3.2 report](weaveql-temporal-verification.md)
records the previous regional model.
