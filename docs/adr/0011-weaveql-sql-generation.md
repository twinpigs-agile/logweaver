# ADR 0011 — WeaveQL SQL generation

- **Date** 2026-12-31
- **Status** Accepted
- **Superseded by** [ADR 0013](0013-pull-based-weaveql-execution.md) in part, for physical attachment delivery only.
- **Superseded by** [ADR 0020](0020-identifier-only-query-results-and-on-demand-event-retrieval.md) in part, for the outer result layout.

## Context

The project author approved a SQL compilation boundary for the analyzed
event model. Readers need repeatable history, independently advancing
incremental intervals and searches that preserve surrounding events.

## Decision

Expose a database-independent virtual generator over semantically analyzed
programs. SQLite is the first dialect. Generate one parameterized, read-only
statement per retrieval, returning complete events with separate ingestion
metadata. Require no persistent schema changes.

The caller owns execution time, watermarks, direction and continuation.
Historical and incremental requests are independent. Navigation may narrow
the main search while leaving the primary history and nested selections intact.

## Alternatives considered

- Returning intermediate collections for client-side filtering would move
  ordering, alignment and limit handling out of the database.
- Keeping a server cursor between pages would couple navigation to a live
  session and a retained transaction.
- Embedding dialect details in the IR would constrain additional backends.

## Consequences

Generators need no connection. Each dialect must preserve types, sequence
semantics and scope or report a limitation. The execution layer must bind
the supplied values, establish a consistent read view and track delivery.
A watermark bounds visibility of inserts but cannot preserve deleted rows.
Runtime helper choices and wire formats are outside this decision.

## Related decisions and specifications

- [Ingestion](0007-database-local-event-ingestion-sequence.md), [event model](0008-event-oriented-weaveql-query-model.md), [severity](0009-ascending-severity-codes.md) and [format policy](0010-pre-release-persistent-format-compatibility-policy.md).
- [SQL generation](../../openspec/specs/weaveql-sql/spec.md) and [semantic analysis](../../openspec/specs/weaveql-analysis/spec.md).
