# ADR 0032 — Responsive two-thread viewer and immutable viewport snapshots

- **Date** 2027-01-02
- **Status** Accepted

## Context

A vector growth in the [V0 measurements](../viewer-index.md#implications-for-the-desktop-viewer)
exceeded a frame at 60 FPS. RPC and event readiness can take much longer.
The architect made independent interaction mandatory in V0.2.

## Decision

Use two principal threads per viewer process. The GUI owns interaction,
widgets, model and painting. A shared KJ worker owns native sessions,
mutable selections, chronological indexes, anchors requiring lookup,
caches and retrieval. Exchange bounded asynchronous commands and immutable
presentation snapshots. Coalesce replaceable traffic by view and reject
obsolete generations. Show available data immediately and tolerate gaps.

The GUI must never wait on worker progress. Model reads and painting
cannot request work or mutate caches. This invariant applies through
cancellation and shutdown and is a graphical acceptance criterion.

## Alternatives considered

Sharing a locked mutable index makes input latency depend on merges.
A full second presentation index duplicates memory. A separate presentation
thread adds synchronization and remains conditional on measured RPC stalls.

## Consequences

Snapshots retain bodies beyond eviction. Budget pending and previous
snapshots, check the cost of final release and measure movement separately
from content latency. There is no hard real-time guarantee.

## Related decisions and specifications

- [Viewport ownership](0029-viewport-prefetch.md) and [preview](0030-viewport-preview.md)
- [Desktop contract](../../openspec/specs/desktop-viewer/spec.md) and [delivery](../viewer-architecture.md#asynchronous-delivery)
