## Context

Preserve [shared bodies](../../../../docs/adr/0026-viewer-selections-and-cache.md), [original times](../../../../docs/adr/0027-event-index-timestamps.md) and [chronological order](../../../../docs/adr/0028-chronological-presentation-index.md).

## Goals / Non-Goals

Provide bounded local lookup and incremental readiness for materialized rows. Preserve atomic native calls and all selection and persistence contracts. Defer Qt integration.

## Decisions

[ADR 0029](../../../../docs/adr/0029-viewport-prefetch.md) adds per-tab distance retention. A serial owner submits bounded priority batches with unique tickets. Reconcile overlap by key and drop obsolete branches on the KJ loop. Keep shared bodies in the existing history LRU. Share matching live requests without retaining a permanent registry.

## Risks / Trade-offs

Directional demand can waste work on jumps. Explicit visible overflow can still run out. Measure the cost of maintaining bounded priorities, pressure and useful prefetch before recommending defaults.
