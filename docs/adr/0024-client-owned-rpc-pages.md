# ADR 0024 — Client-owned RPC pages

- **Date** 2027-01-01
- **Status** Accepted

## Context

The viewer can request visible events before the full page arrives. It
must distinguish a successfully accepted page from a prefix left by
disconnection or execution failure. The author approved this choice if
N1 verified ordering, acknowledgment and continuation.

## Decision

Return one logical page per query using a fresh receiver, ordered
streaming pushes and one awaited ordinary finish on success. The first
block establishes the origin. Accept identifiers into owned storage
before resolving callbacks. Keep immutable inputs, origin and retry
coordinates at the caller. Check database continuity on reconnect.
Fetch event batches and attachment ranges with ordinary calls.

## Alternatives considered

Server cursors would complicate reconnect and retention. A single large response would delay first paint and increase peak memory.

## Consequences

Streaming send readiness alone cannot commit a page. Bound outstanding
pushes and wait for both finish and successful query return. A partial
prefix is provisional. Acknowledge an incremental upper bound only after
successful exhaustion. Discard stale callbacks on cancellation. Retries
may repeat identifiers and retention may remove previously seen rows.

## Related decisions and specifications

- [Identifier delivery](0020-identifier-only-query-results-and-on-demand-event-retrieval.md) and [database identity](0022-persistent-database-identity.md).
- [Local query RPC](../../openspec/specs/local-query-rpc/spec.md).
- [Protocol](../rpc-protocol.md) and [N1 evidence](../rpc-prototype-verification.md).
