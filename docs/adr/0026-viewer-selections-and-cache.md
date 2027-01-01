# ADR 0026 — Independent viewer selections and shared event bodies

- **Date** 2027-01-01
- **Status** Accepted
- **Superseded by** [ADR 0027](0027-event-index-timestamps.md) in part, for the materialized entry type and future display order.

## Context

N2 shared a cursor between history and live arrivals. It could neither
resume that history nor distinguish a late lookup from a newer viewport.
The author requires continued browsing while increments arrive and
stable event references for independent inspection windows.

## Decision

Keep one logical origin and two independently scheduled page operations.
Each owns its retrieval order, provisional prefix and committed boundary.
Keep historical and incremental IDs in separate arrays. Ascending history
must exhaust before crossing to arrivals. Descending history starts at
the adjacent edge. Expose presentation order without relocating IDs.

Share immutable event bodies within a verified database history. Bound
cache ownership by bytes and entries. Scope keys to the database UUID
and ingestion ID, invalidate on discontinuity and keep attachment ranges
separate. Only the current viewport can update the display. Coalesce
interactive refresh at the viewer independently of publication.

## Alternatives considered

One array needs insertions or relocation as gaps close. Per-tab caches
duplicate event bodies. A server delay imposes viewer pacing on every
consumer.

## Consequences

Stable references may outlive retention and cache eviction. Total client
memory includes those references and each materialized index. Historical
and incremental predicates keep their original evaluation horizons.
A same-UUID restore may need explicit invalidation.

## Related decisions and specifications

- [Identifiers](0020-identifier-only-query-results-and-on-demand-event-retrieval.md) and [database identity](0022-persistent-database-identity.md)
- [Transport](0023-local-capnp-rpc.md), [pages](0024-client-owned-rpc-pages.md) and [daemon](0025-single-process-daemon.md)
- [Native queries](../../openspec/specs/local-query-rpc/spec.md) and [viewer](../viewer-design.md)
