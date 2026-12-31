# Design

## Context

[ADR 0008](../../../../docs/adr/0008-event-oriented-weaveql-query-model.md) defines complete logical events. [ADR 0011](../../../../docs/adr/0011-weaveql-sql-generation.md) requires one bound statement. Preserve [exact comparisons](../../../../docs/adr/0012-exact-mixed-numeric-comparisons.md) and [W3 delivery](../../../../docs/adr/0013-pull-based-weaveql-execution.md). Physical narrowing needs no new ADR.

## Goals / Non-Goals

Keep W2.1 endpoint reuse. Exclude unrelated columns before materialization. Keep projection internal to SQLite generation. Do not alter the language, reader, schema or storage.

## Decisions

Collect column demand as expressions compile and finish the projection after all consumers are known. This reuses binding resolution and avoids a second traversal. Carry order keys and ingestion identity through the nested source and push binary length to the event table. Compare with an ID-only endpoint using an indexed lookup in the same statement. The latter keeps the endpoint small but can repeat lookups for several fields. The three-field experiment added three indexed searches. The selected projection retained one endpoint without those probes. SINGLE consumes at most two rows of the narrow input so SQLite can compute binary length before aggregation. See the [plan comparison](../../../../docs/weaveql-sql-verification.md#w31-nested-event-fields).

## Risks / Trade-offs

- A reused or limited source can itself be materialized. Test both source and endpoint width.
- A binary predicate needs actual data. Verify bytes separately under normal limits.
- A resource limit detects oversized values only. Also inspect SQL, plans and statement counters.
