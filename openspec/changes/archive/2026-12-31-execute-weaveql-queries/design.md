# Design

## Context

[ADR 0013](../../../../docs/adr/0013-pull-based-weaveql-execution.md) updates the physical result in [ADR 0011](../../../../docs/adr/0011-weaveql-sql-generation.md).
Keep [ingestion identity](../../../../docs/adr/0007-database-local-event-ingestion-sequence.md), the [event model](../../../../docs/adr/0008-event-oriented-weaveql-query-model.md), [severity](../../../../docs/adr/0009-ascending-severity-codes.md), [current formats](../../../../docs/adr/0010-pre-release-persistent-format-compatibility-policy.md) and [numeric semantics](../../../../docs/adr/0012-exact-mixed-numeric-comparisons.md).

## Goals / Non-Goals

Use the existing compiler and one independent SQLite reader per executor. No parser, protocol, viewer, background work or schema change.

## Decisions

Each synchronous call ends a deferred read transaction before returning owned values. Keep H and T in the caller's origin. Use W2 page coordinates and track remaining allowance separately from count and byte limits. Look ahead one match without advancing past it. Decode a common physical projection with length(blob). Fetch binary slices by indexed ID with substr on the WITHOUT ROWID table.

## Risks / Trade-offs

One caller per instance. Independent readers can overlap. Retention can change subsequent results. A single large message may exceed the byte target. SQLite can process a full blob internally. Inspect transaction state directly after successes and failures.
