# Proposal

## Why

A late event or another storage can arrive below any source counter or timestamp already seen. SQLite needs a durable way to identify the groups of rows that became visible together.

## What Changes

- Add an indexed batch identifier to stored rows and a persistent singleton watermark. Publish both with the existing checkpoint.
- **BREAKING** Upgrade the previous SQLite layout atomically. Reserve zero for its rows and reject old inserts that omit the new field.
- Keep the original identity, CRC, time, retention and collision policy independent of database order.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `sqlite-persistence` — schema upgrade, watermark, transactions and range access.
- `event-collection` — independent ordering across snapshots, sources and retries.
- `event-retention` — keep the watermark and surviving assignments through expiration.

## Impact

The author approved ADR 0006 for the internal database contract. Preserve ADR 0001 and the client, storage and diagnostic boundaries in ADRs 0002–0005. Changes affect SQLite, database test doubles, fixtures and documentation. No client, record, WeaveQL or network changes.
