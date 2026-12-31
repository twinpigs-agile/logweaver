# Proposal

## Why

A transaction can contain more rows than a reader's page. One identifier per event lets the reader resume at the exact boundary and include late arrivals.

## What Changes

- **BREAKING** Replace the version 1 transaction number and internal watermark API with a unique ingestion sequence per database under author-approved ADR 0007, superseding ADR 0006.
- Upgrade both earlier layouts atomically to version 2 with deterministic historical ordering.
- Preserve formatting-independent validation, source identity, collision policy and checkpoint progress.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `sqlite-persistence` assigns individual numbers, validates and upgrades the schema and supports indexed ranges.
- `event-collection` preserves snapshot order among inserted events across independent sources.
- `event-retention` preserves the sequence and allows gaps.

## Impact

The daemon database abstraction, SQLite backend, test doubles, fixtures and deployment guidance change. No public logging, storage, query language or delivery changes are required.
