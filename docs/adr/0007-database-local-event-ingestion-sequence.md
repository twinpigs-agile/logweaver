# ADR 0007 — Database-local event ingestion sequence

- **Date** 2026-12-31
- **Status** Accepted
- **Superseded by** [ADR 0021](0021-sqlite-event-layout.md) in part, for the separate ingestion index only.
- **Supersedes** [ADR 0006](0006-database-local-ingestion-batch-identifiers.md)
- **Superseded by** [ADR 0010](0010-pre-release-persistent-format-compatibility-policy.md) in part, for automatic migration only.

## Context

A reader can reach its page limit halfway through a single transaction.
Resuming after the shared batch number would skip the remaining rows.
Resuming at that number would repeat rows unless the reader carried a
second cursor. The project author explicitly approved replacing ADR 0006.

## Decision

Keep `(storage_id, counter)` as original identity and `utc_ns` as event time.
Assign each newly persisted row, including a replacement diagnostic, a unique
positive signed 64-bit `ingestion_id` in this database. Independent databases
can number the same event differently. Allocation has no effect on source
counters, original CRCs, checkpoints or collision decisions.

After acquiring SQLite writer ownership, read the singleton watermark once.
Start at zero and give the first row 1. Advance locally only on successful
insertions in snapshot order. Duplicates and discarded collisions consume
nothing. Publish the final value once if changed, together with the new rows
and checkpoint. Rollback permits reuse of tentative numbers. A committed
number can never be reused. At INT64_MAX continue resolving existing keys
and fail the entire transaction if any new row needs another number.

For historical rows establish a deterministic sequence from 1 by reception
time in the unversioned schema or by batch number in version 1. Break ties
by storage UUID then counter. Initialize the watermark to the number of
surviving rows. Exact historical insertion order was never recorded.

## Alternatives considered

- Keeping transaction identifiers requires a compound cursor or variable page sizes.
- Source counters overlap between storages. Event time can regress and reception times can tie.
- Allocating from surviving rows would reuse identifiers after expiration.

## Consequences

A unique index supports exact page sizes with a single strict boundary
(`>` ascending or `<` descending). Use `(lower, upper]` for incremental
reads including late events and `<= upper` for a fixed insertion horizon.
UTC retention can leave gaps or remove all rows without lowering the
watermark. A horizon cannot prevent deletion. Track progress per database
and establish fresh cursors after migration or restoration.

Each attempted new row adds a checked integer step and index maintenance.
The writer keeps direct payload bindings and uses at most two metadata
statements per snapshot. The one-time rebuild needs writer ownership,
temporary table, sorting, index and WAL space. Upgrade all writers together.

## Related decisions and specifications

- [ADR 0001](0001-tolerate-event-identity-collisions.md) governs incoming conflicts.
- [SQLite persistence](../../openspec/specs/sqlite-persistence/spec.md), [collection](../../openspec/specs/event-collection/spec.md) and [retention](../../openspec/specs/event-retention/spec.md).
