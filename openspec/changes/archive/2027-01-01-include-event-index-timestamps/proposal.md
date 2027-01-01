## Why

A viewer needs occurrence times even for rows whose bodies have never been loaded or have expired.

## What Changes

Deliver signed original UTC nanoseconds with each ingestion ID in one contiguous index. Keep every retrieval position in ingestion order. Rebuild both RPC peers for the new contract.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `weaveql-sql` projects both integers in the outer query.
- `weaveql-execution` owns 16-byte entries with ID-only continuations.
- `local-query-rpc` delivers, budgets and retains those entries.

## Impact

ADR 0027 replaces the physical result of ADR 0020 and clarifies viewer order under ADR 0026. No persistent, logging API or runtime dependency changes.
