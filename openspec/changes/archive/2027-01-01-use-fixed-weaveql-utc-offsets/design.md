# Design

## Context

[ADR 0015](../../../../docs/adr/0015-fixed-utc-offsets-for-weaveql-calendar-operations.md) partially supersedes
[ADR 0014](../../../../docs/adr/0014-calendar-types-and-timezone-aware-temporal-comparisons.md) with author approval.

## Goals / Non-Goals

Keep [typed expressions](../../../../docs/adr/0008-event-oriented-weaveql-query-model.md),
[one statement](../../../../docs/adr/0011-weaveql-sql-generation.md),
[exact comparisons](../../../../docs/adr/0012-exact-mixed-numeric-comparisons.md)
and [caller-owned state](../../../../docs/adr/0013-pull-based-weaveql-execution.md).
Exclude parser, viewer implementation, regional data, client and format changes.

## Decisions

Carry signed minutes by value. Validate literal offsets during analysis and
execution offsets during generation. Use floor seconds plus a nonnegative
fraction to keep projections exact even outside the nanosecond range.
Compute midnight minus the offset for each cut. Bind one numeric offset
for deterministic SQLite projections. Remove regional lookups and caches.

## Risks / Trade-offs

Fixed wall clocks can differ from historical regional clocks. Verify
negative timestamps, both limits, continuation retries, offset precedence,
indexable UTC ranges and identical behavior throughout the year.
