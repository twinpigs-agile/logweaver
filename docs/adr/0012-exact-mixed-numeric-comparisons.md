# ADR 0012 — Exact mixed numeric comparisons

- **Date** 2026-12-31
- **Status** Accepted

## Context

W1 allows integers and reals at compatible numeric positions. Converting
every integer to the common real type before comparing can collapse distinct
values. The project author explicitly approved the comparison rule in W2.2.

## Decision

WeaveQL compares the exact signed 64-bit integer with the represented
finite double. The mathematical order of those values defines equality
and ordering. This applies to scalar and composite expressions, membership,
chains and selection by value. Keep the original value through selection
even when a mixed sequence has a common logical real type. Arithmetic
uses its own result and promotion rules. Preserve three-valued logic.

## Alternatives considered

- Promoting both sides to double can make adjacent large integers equal.
- A tolerance changes the meaning of equality and ordering.
- Reconstructing a source decimal would require information absent from
  the typed value and could compare a different number.

## Consequences

Equivalent expressions must agree across query forms and future dialects.
Each backend must preserve numeric representations up to the operation
that needs a conversion and verify its comparison and aggregation behavior.
The clarification changes no serialized representation or public logging API.

## Related decisions and specifications

- [Event model](0008-event-oriented-weaveql-query-model.md) and [SQL generation](0011-weaveql-sql-generation.md).
- [Types](../../openspec/specs/weaveql-types/spec.md), [operations](../../openspec/specs/weaveql-operations/spec.md) and [SQL](../../openspec/specs/weaveql-sql/spec.md).
- [Functional verification](../weaveql-sql-verification.md#w22-exact-mixed-numeric-comparisons).
