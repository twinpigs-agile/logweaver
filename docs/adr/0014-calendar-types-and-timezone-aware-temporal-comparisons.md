# ADR 0014 — Calendar types and timezone-aware temporal comparisons

- **Date** 2027-01-01
- **Status** Accepted
- **Superseded by** [ADR 0015](0015-fixed-utc-offsets-for-weaveql-calendar-operations.md) in part, for zone selection, historical rules, local timestamp resolution and day boundaries.

## Context

The project author approved calendar filtering in W3.2. Applications record
UTC instants. A local day can change length or disappear and the same local
hour can occur twice.

## Decision

Keep signed Unix nanoseconds and physical duration arithmetic. Add distinct
Gregorian dates and nanosecond times of day. Interpret combined local values
in the caller's IANA zone unless an explicit offset supplies the instant.
Default to UTC. Keep the identifier and original NOW together throughout
history, navigation, retries and all incremental intervals.

Compare timestamps to calendar values by extracting the corresponding local
component at each instant. Use standard C++20 chrono calendar and timezone
facilities. Reject unknown zones, gaps and ambiguous local literals without
an explicit offset. Preserve storage and schema.

## Alternatives considered

- A fixed UTC offset per query loses transitions.
- Substituting midnight for date equality excludes nearly the entire day.
- Machine-local settings make results dependent on the reader host.

## Consequences

Named zones require usable runtime data. Different data releases can revise
an interpretation. Constant day bounds often permit indexed UTC selection.
Recurring times require per-instant conversion. The logging client remains
independent of timezone data.

## Related decisions and specifications

- [Event model](0008-event-oriented-weaveql-query-model.md), [SQL generation](0011-weaveql-sql-generation.md), [exact comparisons](0012-exact-mixed-numeric-comparisons.md) and [execution](0013-pull-based-weaveql-execution.md).
- [Calendar semantics](../weaveql-temporal-semantics.md), [comparison rules](../../openspec/specs/weaveql-operations/spec.md), [scope](../../openspec/specs/weaveql-analysis/spec.md) and [execution](../../openspec/specs/weaveql-execution/spec.md).
