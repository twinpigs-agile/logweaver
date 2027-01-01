## Context

The existing v5 covering index already contains both required integers.

## Goals / Non-Goals

Preserve every query coordinate and payload API. Defer chronological rendering and navigation algorithms.

## Decisions

- [ADR 0027](../../../../docs/adr/0027-event-index-timestamps.md) revises the result layout of [ADR 0020](../../../../docs/adr/0020-identifier-only-query-results-and-on-demand-event-retrieval.md) and [ADR 0026](../../../../docs/adr/0026-viewer-selections-and-cache.md). Own pairs in one vector per range and use only IDs for positions, viewport lookup and cache keys.
- Change the LogReader interface ID. A list upgrade alone could supply zero timestamps to a new reader. Inline both integers in every block and keep receiver fences.
- Charge bounded native chunks, pending assembly and streaming buffers before admission. Retain existing worker and loop ownership, cancellation and delivery lifetimes.

## Future viewer contract

The [fixed-height table](../../../../docs/viewer-design.md#stable-viewport-anchoring)
will place every materialized entry by (utc_ns, ingestion_id) at the
next applicable update. Keep the visible selection or center event at
its saved pixel offset by identity in a continuous database history.
The chronological key can support lookup without a separate full row
map. Preserve off-screen selections independently. Follow Tail tracks
the latest chronological edge, including updates with late arrivals.
Apply the [exception rules](../../../../docs/viewer-navigation.md#exceptions)
and [graphical scenarios](../../../../docs/viewer-navigation.md#future-viewport-verification)
during viewer development. N2.2 implements only the required metadata.

## Risks / Trade-offs

Doubling payload can increase bandwidth and reduce concurrent admission. Compare Release loopback trials, SQLite plans and actual vector capacities. Deploy matching peers together. See [verification](../../../../docs/rpc-n22-verification.md).
