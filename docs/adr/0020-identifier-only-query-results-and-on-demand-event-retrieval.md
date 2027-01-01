# ADR 0020 — Identifier-only query results and on-demand event retrieval

- **Date** 2027-01-01
- **Status** Accepted
- **Superseded by** [ADR 0027](0027-event-index-timestamps.md) in part, for the physical selection layout.
- **Supersedes** [ADR 0011](0011-weaveql-sql-generation.md) in part, for the physical outer result layout.
- **Supersedes** [ADR 0013](0013-pull-based-weaveql-execution.md) in part, for event delivery and chunk accounting.

## Context

The author approved independent selection and loading in W4.2. A viewer
needs positions for a long result but complete text for a small viewport.
Selecting every message makes navigation pay for rows the user may never see.

## Decision

Keep the [logical event model](0008-event-oriented-weaveql-query-model.md).
Execute a program or search with one parameterized selection statement
returning only database-local ingestion IDs in delivery order. Count
identifiers independently of logical page size. Preserve the fixed query
context, watermarks, search scope and caller-owned continuations.

Replace single-event lookup with get_events over an ordered ID span.
Return one owned result with exactly one position per input, including
duplicates and explicit missing entries. Only selection has a continuation.
Limit input count and aggregate event bytes independently. Charge shared
immutable payloads once. Reject excess with a structured request to reduce
the list, without partial success. Allow a single oversized event when
the request contains exactly one ID. Internal groups share one snapshot. Only read_attachment delivers binary content. Finish each read
transaction within its call.

## Alternatives considered

Full delivery avoids a second lookup for exports but copies invisible
rows. Two selectable modes increase the number of contracts. Per-ID
queries add preparation overhead. Keeping a transaction open across
requests would tie retention to viewer activity.

## Consequences

Tabs may keep dense ID arrays and share cached payloads per database
instance. Retention can erase a match before retrieval. No replacement
or query replay occurs. A replaced database invalidates IDs and caches.
Fetching every payload requires another pass and additional round trips.
The single selection statement, short reads, independent history and
increments, and separate attachment ranges remain in force.

## Related decisions and specifications

- [Ingestion order](0007-database-local-event-ingestion-sequence.md)
- [Execution](../../openspec/specs/weaveql-execution/spec.md) and [SQL](../../openspec/specs/weaveql-sql/spec.md)
- [Interface and examples](../weaveql-query-execution.md)
