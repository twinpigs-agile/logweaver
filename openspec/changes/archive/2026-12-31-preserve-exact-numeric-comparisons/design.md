# Design

## Context

[ADR 0008](../../../../docs/adr/0008-event-oriented-weaveql-query-model.md) preserves event identities and type checking. [ADR 0011](../../../../docs/adr/0011-weaveql-sql-generation.md) requires one parameterized statement. [ADR 0012](../../../../docs/adr/0012-exact-mixed-numeric-comparisons.md) establishes exact numeric comparison across dialects.

## Goals / Non-Goals

Keep the static type lattice, NULL rules and alignment. Avoid a new SQL function, decimal parsing, changes to the retrieval API or new storage.

## Decisions

Use W1 common types for compatibility, shape and arithmetic results. Keep each numeric leaf in its original storage class through recursive projection and selection. Use native SQLite numeric comparison. Enforce real arithmetic at the point of calculation, including reductions feeding arithmetic.

## Risks / Trade-offs

Check both operand orders, column affinity, VALUES order, materialized bindings and subqueries using synthetic events. Test the signed limits and adjacent doubles without out-of-range conversions. Verify plans independently of exact planner text.
