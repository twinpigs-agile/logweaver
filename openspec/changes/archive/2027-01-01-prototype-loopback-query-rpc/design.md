## Context

The local viewer experiment needs concurrent work without handing SQLite statements to KJ.

## Goals / Non-Goals

Verify ordering, lifetime and cost on fresh loopback fixtures. No production endpoint, discovery or authentication.

## Decisions

- [ADR 0023](../../../../docs/adr/0023-local-capnp-rpc.md) separates generated types and worker-owned SQLite connections.
- [ADR 0024](../../../../docs/adr/0024-client-owned-rpc-pages.md) keeps logical state and database UUID at the caller.

## Risks / Trade-offs

Streaming send readiness is not acceptance. Test blocked receivers and callback failures. Bound queued jobs and install per-job cancellation. Join workers before deleting the fixture.

## Ownership and invalidation

The [protocol](../../../../docs/rpc-protocol.md) defines the active page, bounded
queue, per-worker connections and subscription lifetime. A KJ promise owns
each page. A worker owns the native job until completion or cooperative
cancellation. No generated reader crosses that boundary. A different
database identity invalidates saved coordinates. Neither persistent format
changes. See [N1 evidence](../../../../docs/rpc-prototype-verification.md).
