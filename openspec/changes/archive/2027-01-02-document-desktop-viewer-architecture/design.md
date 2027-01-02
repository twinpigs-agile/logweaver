# V0.2 design

## Context

[Native RPC](../../../../docs/rpc-protocol.md#native-session-and-viewer) already has a KJ owner and provisional delivery.
[Presentation](../../../../docs/viewer-index.md) consumes committed entries. Neither layer implements a GUI.

## Goals / Non-Goals

Make ownership, latency boundaries and independent workspaces reviewable.
Keep tests and measurements of the headless path intact. No GUI, settings,
interprocess coordination, new network operations or database changes.

## Decisions

- [ADR 0030](../../../../docs/adr/0030-viewport-preview.md) receives explicit approval. Keep gesture timing separate from refresh.
- [ADR 0031](../../../../docs/adr/0031-qt-event-table.md) uses model/view to avoid per-cell allocation and rebuilding desktop selection from scratch.
- [ADR 0032](../../../../docs/adr/0032-viewer-snapshots.md) keeps the mutable index on KJ. Bounded, generation-checked snapshots avoid locking the GUI during growth.
- [ADR 0033](../../../../docs/adr/0033-viewer-workspaces.md) allows independent lifetimes without requiring a worker per window.
- The approved [clipboard navigation](../../../../docs/viewer-navigation.md#clipboard-time-navigation) transfers an absolute instant without coupling windows. A lower bound on the existing chronological index avoids a scan and makes no global search claim.
- [ADR 0034](../../../../docs/adr/0034-event-table-layouts.md) gives settings stable identities across column changes.
- [ADR 0035](../../../../docs/adr/0035-query-optimization.md) leaves physical decisions on the server to account for backend and ingestion constraints.

## Risks / Trade-offs

- An old placement could undo a gesture. Bind restoration to the demand and presentation revisions and invalidate former receivers on a move.
- Immutable events can outlive eviction. Account for simultaneous owners and measure final release.
- A merge can stall KJ. Measure delivery separately from GUI frame time before splitting the worker.
- Future functionality can look implemented. Separate prospective capability specs and mark all graphical checks as planned.

## Open Questions

Toolchains, Qt model limits, bridge mechanics, persistence conflicts,
Ctrl-click destination, global chronological search and backend-specific administration remain for later design.
