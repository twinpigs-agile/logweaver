# ADR 0035 — Server recommendations for query optimization after the MVP

- **Date** 2027-01-02
- **Status** Accepted

## Context

An index that accelerates one query may consume space and delay ingestion.
The architect approved a backend-independent approach for after the MVP.

## Decision

Offer **Optimize this query** through the LogWeaver server. Recommend
only supported actions and explain uncertainty and write costs. Require
explicit approval and separate administrative privileges for changes.
Execute asynchronously. Protect mandatory structures and distinguish
approved optional structures during future validation. Preserve logical
query and ingestion contracts.

## Alternatives considered

Direct database administration by the viewer would couple it to one engine.
Automatic indexing could interrupt writes without an informed decision.
The server may recommend reuse or no change.

## Consequences

A future backend must expose its capabilities and manage contention,
failure and removal. The current SQLite v5 validation, RPC interface and
reader rights do not change. No AI component is required.

## Related decisions and specifications

- [Mandatory indexes](0021-sqlite-event-layout.md) and [daemon isolation](0025-single-process-daemon.md)
- [Post-MVP contract](../../openspec/specs/query-optimization/spec.md) and [workflow](../query-optimization.md)
