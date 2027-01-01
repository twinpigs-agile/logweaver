## Context

[ADR 0027](../../../../docs/adr/0027-event-index-timestamps.md) supplies the presentation key while [ADR 0026](../../../../docs/adr/0026-viewer-selections-and-cache.md) owns two independent retrieval cursors.

## Goals / Non-Goals

Implement chronological materialization, complete-key operations and pixel anchor resolution. Keep the GUI, scrollbar control, search semantics and ownership transfer open.

## Decisions

[ADR 0028](../../../../docs/adr/0028-chronological-presentation-index.md) specifies opposite physical directions around a fixed median. A caller serializes mutations. Accept a disposable vector or copy a borrowed range. Filter replays before reserving both sides and merging from their ends. Keep anchor lifetime local to a selection, including same-UUID resets under [ADR 0022](../../../../docs/adr/0022-persistent-database-identity.md).

Keep the lazy body contract of [ADR 0020](../../../../docs/adr/0020-identifier-only-query-results-and-on-demand-event-retrieval.md). Only committed prefixes reach presentation in the integration test. The query model retains provisional results. No protocol, storage, logging hot path or synchronization change.

## Risks / Trade-offs

Backfill and appends are cheap when capacity suffices. An interior insertion or reallocation can move millions of entries. Measure both against a single sorted vector, including temporary memory and retained retrieval copies.
