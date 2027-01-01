# ADR 0027 — Original timestamps in the event index

- **Date** 2027-01-01
- **Status** Accepted
- **Supersedes** [ADR 0020](0020-identifier-only-query-results-and-on-demand-event-retrieval.md) in part, for the physical result and its size.
- **Supersedes** [ADR 0026](0026-viewer-selections-and-cache.md) in part, for the two arrays' element type and future presentation order.

## Context

The architect approved chronological presentation in N2.2. Events can arrive
arbitrarily late and their bodies may expire before the viewer inspects them.

## Decision

Select and transport each ingestion ID with the original signed UTC nanoseconds
in a 16-byte entry. Keep both ranges in retrieval order. Only the ingestion ID
determines pagination, positions and watermark progress. Keep lazy payload
lookup keyed by database and ingestion ID.

The future viewer will present available entries by (utc_ns, ingestion_id).
This is the sole normal table order. Additional pages may insert events
anywhere. Leave chronological search, sorting and merging algorithms open.

The architect also approved [stable viewport anchoring](../viewer-design.md#stable-viewport-anchoring)
for the future fixed-height table. Anchor the visible selection or the
center event by ingestion ID within the same database history. Preserve
its vertical pixel offset independently of selection and chronological
rank. Follow Tail keeps the newest edge at the bottom. Use the nearest
surviving chronological neighbor after removal, clamp at scroll limits
and invalidate the anchor on lost continuity. A composite-key lookup
can avoid a second full position map. See the
[restoration rules](../viewer-navigation.md#restoring-the-viewport).

## Alternatives considered

Fetching every body defeats lazy lookup. Paging by occurrence time would
miss late arrivals with the existing continuation model. Parallel arrays
would require synchronized mutation on every retry.

## Consequences

The raw index doubles in size. The existing covering index includes both
columns. Rebuild RPC peers together to avoid treating absent timestamps as
the epoch. Persistent formats and the logging client remain unchanged.

## Related decisions and specifications

- [SQLite layout](0021-sqlite-event-layout.md) and [caller-owned pages](0024-client-owned-rpc-pages.md)
- [SQL](../../openspec/specs/weaveql-sql/spec.md), [execution](../../openspec/specs/weaveql-execution/spec.md) and [RPC](../../openspec/specs/local-query-rpc/spec.md)
- [Viewer design](../viewer-design.md) and [navigation](../viewer-navigation.md)
