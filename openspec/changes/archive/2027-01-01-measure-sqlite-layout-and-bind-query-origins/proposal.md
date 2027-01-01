## Why

W4.2 returns ordered identifiers, yet a time filter can still visit every wide event. A path and watermark also cannot distinguish independently created files after reconnect. Measure real selection, payload lookup, writes and retention before choosing the v5 layout.

## What Changes

- Compare synthetic SQLite workloads against W4.2 in Release and document the selected table and indexes.
- **BREAKING** Create only v5 files per ADR 0010. Persist a UUID with the watermark and reject foreign query origins.
- Preserve ingestion, retention, ordered complete retrieval and WeaveQL semantics. Record separate Accepted decisions following ADRs 0007, 0019 and 0020.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `sqlite-persistence`: validate v5 layout and persistent database state.
- `weaveql-sql`: combine validated backward bounds on the outer selection.
- `weaveql-execution`: bind reusable query coordinates to one database instance.

## Impact

SQLite daemon and reader, internal interfaces, isolated tests, benchmark and documentation. No migration, client ABI, ring format or networking changes.
