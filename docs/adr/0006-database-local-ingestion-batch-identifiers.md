# ADR 0006 — Database-local ingestion batch identifiers

- **Date** 2026-12-31
- **Status** Superseded
- **Superseded by** [ADR 0007](0007-database-local-event-ingestion-sequence.md)

## Context

The collector processes rings independently. Several storages can share a database, and an older event can commit after a newer one. A reader needs a stable boundary between groups of rows published to this database. The project author explicitly approved this decision.

## Decision

Keep three independent facts. The pair `(storage_id, counter)` identifies the original event. Its `utc_ns` describes event time under the existing conversion policy. The database assigns `batch_id` to describe the commit that inserted the row. It contributes nothing to the source record, its CRC or collision comparisons. Different databases can assign different values to the same event.

Start the persistent database watermark at zero. In one serialized write transaction assign the next positive signed 64-bit integer to every new row, including replacement diagnostics. Commit those rows, one watermark advance and checkpoint progress together. At exhaustion fail any required insertion without wrapping. Empty, duplicate-only, discarded-only and checkpoint-only calls consume no number. A rollback leaves the candidate available. A retry after lost acknowledgement preserves prior assignments.

Upgrade the immediately preceding layout atomically. Reserve zero for historical rows whose ingestion order is unknown. Reject new unnumbered rows. Retention by UTC can remove part or all of a batch without changing surviving numbers, checkpoints or the watermark.

## Alternatives considered

- Source counters order one storage and can arrive out of order across rings.
- Original timestamps miss late arrivals. Reception timestamps can tie or regress with the clock.
- A separate sequence per event adds ordering work within an atomic publication.
- Per-source and per-ring cursors require readers to track every origin and discover new ones.
- Deriving the next value from surviving rows would reuse committed numbers after expiration.

## Consequences

Incremental queries and future synchronization can use a database-local interval `(lower, upper]`. The identifier gives no order within a batch, global identity or guarantee that historical rows remain available. A reader needing legacy data must include zero in its initial scan. Independent or restored databases require their own progress tracking.

Costs include an integer per row, a non-unique range index, one persistent state row, and a bounded amount of metadata work per transaction. The one-time upgrade needs a writer slot and space to build the index. Upgrade all writers before resuming ingestion. Client logging and the default WeaveQL schema remain unchanged.

## Related decisions and specifications

- [ADR 0001](0001-tolerate-event-identity-collisions.md) continues to govern incoming conflicts.
- [SQLite persistence](../../openspec/specs/sqlite-persistence/spec.md), [collection](../../openspec/specs/event-collection/spec.md) and [retention](../../openspec/specs/event-retention/spec.md).
