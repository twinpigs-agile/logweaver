## Why

The chronological index is lightweight. A scrolling table needs bounded local body access even while remote retrieval is incomplete.

## What Changes

Add a per-tab controller, prioritized bounded demand, shared immutable ownership, independent inspection and local row states. Record the architect-approved decisions in ADR 0029.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `viewer-presentation` adds local rendering, distance eviction and demand planning.
- `local-query-rpc` adds asynchronous viewport aggregation over existing atomic event calls.

## Impact

Extend the internal viewer, tab adapter, functional tests, benchmarks and design documentation. Preserve the wire protocol, SQL, storage, selection semantics and client APIs.
