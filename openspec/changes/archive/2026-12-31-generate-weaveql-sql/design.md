# Design

## Context

[ADR 0011](../../../../docs/adr/0011-weaveql-sql-generation.md) establishes the generator boundary. Reuse [W1](../../../../docs/adr/0008-event-oriented-weaveql-query-model.md), [ascending codes](../../../../docs/adr/0009-ascending-severity-codes.md), [ingestion order](../../../../docs/adr/0007-database-local-event-ingestion-sequence.md) and [current formats](../../../../docs/adr/0010-pre-release-persistent-format-compatibility-policy.md).

## Goals / Non-Goals

Compile directly from resolved nodes. Keep SQLite types out of the portable interface. No live connection, parser, persistent schema changes or execution service.

## Decisions

Each call owns a fresh emitter with numbered Value parameters, CTEs for shared nested sources and scalar calculations, and direct event ranges. Preserve the full predicate. Use one statement with the same temporal constraints and upper watermark at every event source. Use sequence order plus ascending ingestion ties before logical limits. COUNT counts positions, including NULL. SINGLE requires exactly one position. Other numeric aggregates skip NULL. Use SQL three-valued logic. Sequence positions and order are explicit.

Use real division and signed remainder. Integer and temporal overflow, zero divisors, nonfinite scalar arithmetic and math domain failures yield NULL. Integer SUM overflow remains a SQLite execution error. ROUND uses SQLite nonnegative precision, integer inputs stay exact. Text comparisons use BINARY. Literal matching is case-sensitive. Use UTF-8 character units, one-based substring positions, ASCII case conversion and space trimming. LIKE uses case-sensitive % and _ patterns. Separate deterministic helpers cover optional math, exact result guards and embedded zero handling. Verify these rules with the current schema.

## Risks / Trade-offs

A dialect can reject shapes it cannot preserve. SQLite limits still apply at preparation. Query plans depend on statistics and version. Do not materialize a universal history or require a particular index combination.
