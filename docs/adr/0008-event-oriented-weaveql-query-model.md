# ADR 0008 — Event-oriented WeaveQL query model

- **Date** 2026-12-31
- **Status** Accepted

## Context

Readers need to select original events and relate them to other events in a
bounded history. Arbitrary output schemas, projection aliases, explicit sources,
GROUP BY, HAVING and implicit aggregates complicate that contract. The project
author approved this event model and its revised severity representation.

## Decision

A main predicate selects complete events. Each nested query selects the same
record type with optional local predicate, ordered keys and logical count limit.
A binding has no current event. Access fields on events or aligned collections
and reduce explicit lists or collections. Preserve binding identities and
validate even unused definitions.

Resolve @ constants to typed values. Severity follows the ascending public
codes. Keep $NOW symbolic for one execution-wide timestamp. Timestamps and
durations have distinct signed nanosecond types. Logical time denotes utc_ns.
Check adjacent operands of a consistently directed comparison chain and
retain each interior operand once.

Derive a common history from mandatory main comparisons on time. Descend
through AND only. Preserve all independent timestamp bounds with their
strictness, including both inclusive sides of equality. Require a lower
bound. Intersect at execution. An absent upper bound leaves history open.
A NULL boundary or contradictory interval selects nothing. Follow binding
dependencies transitively to exclude queries and event data, even after a
scalar reduction. Preserve the full predicate for ordinary comparisons,
including mixed chains. Nested predicates can only narrow their own results.

## Alternatives considered

- Arbitrary projections and grouping would require additional name scopes and result schemas.
- Caller-supplied time windows could disagree with mandatory program filters.
- Expanding a chain into comparisons can duplicate an interior expression.

## Consequences

The internal IR changes incompatibly. Analysis owns its typed output and
does no evaluation. Future execution will use ingestion order by default
and to break ties. Page direction, page size, ingestion bounds and watermarks
belong to delivery. They never become event fields or part of the static plan.

## Related decisions and specifications

- [ADR 0007](0007-database-local-event-ingestion-sequence.md) and [ADR 0009](0009-ascending-severity-codes.md).
- [IR](../../openspec/specs/weaveql-ir/spec.md), [types](../../openspec/specs/weaveql-types/spec.md), [operations](../../openspec/specs/weaveql-operations/spec.md), [analysis](../../openspec/specs/weaveql-analysis/spec.md) and [queries](../../openspec/specs/weaveql-queries/spec.md).
