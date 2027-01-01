# ADR 0013 — Pull-based WeaveQL execution

- **Date** 2026-12-31
- **Status** Accepted
- **Supersedes** [ADR 0011](0011-weaveql-sql-generation.md) in part, for physical attachment delivery only.
- **Superseded by** [ADR 0020](0020-identifier-only-query-results-and-on-demand-event-retrieval.md) in part, for event delivery and chunk accounting.

## Context

The project author approved local execution over analyzed event selections.
Processing a page can take arbitrarily long. Keeping a reader transaction
between calls would pin a database snapshot. Large attachments would also
dominate ordinary browsing even when a caller needs only their metadata.

## Decision

Provide a database-independent C++ pull interface with SQLite as its first
backend. Each execution of an analyzed program or navigation search returns
one independently owned chunk. The caller retains all logical continuation
state. Keep historical navigation and incremental operation independent.
Sample NOW once for the original query and reuse it for every continuation,
retry, search and subsequent interval of that query.

Finish the read transaction before returning. No transaction spans calls.
Configure chunk event and byte targets independently of logical pages.
Return a single oversized event alone and intact.

Ordinary results and individual lookups include attachment format and byte
length only. Preserve the full logical event for predicates. Only a separate
operation delivers attachment bytes, supporting partial ranges. Keep the
existing schema and the other decisions of ADR 0011.

## Alternatives considered

- A persistent cursor would couple reader lifetime to caller delays.
- Inline payloads would force readers to transfer unused data.
- Refreshing NOW on increments would shift the original temporal selection.

## Consequences

The caller chooses when to accept progress. An ingestion horizon excludes
later arrivals but allows retention to remove rows between calls. An
attachment can disappear before a later range request. A new independent
query is required to sample a new execution time.

## Related decisions and specifications

- [Ingestion order](0007-database-local-event-ingestion-sequence.md) and [event model](0008-event-oriented-weaveql-query-model.md).
- [Execution](../../openspec/specs/weaveql-execution/spec.md), [SQL generation](../../openspec/specs/weaveql-sql/spec.md) and [implementation](../weaveql-query-execution.md).
