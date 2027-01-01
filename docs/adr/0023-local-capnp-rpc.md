# ADR 0023 — Local Cap’n Proto RPC

- **Date** 2027-01-01
- **Status** Accepted

## Context

The future native viewer needs concurrent selection, event lookup and
notifications over one connection. The C++20 executor returns owned data and
uses short SQLite transactions. The logging library must stay independent
of RPC. The author approved this decision subject to N1 demonstrating fit.

## Decision

Use Cap’n Proto serialization and two-party RPC with KJ for native
LogWeaver communication. Keep generated objects on the event loop and
transfer owning native values to and from a bounded pool of independent
read-only SQLite connections. N1 limits this to optional test targets on
explicit loopback. This decision does not enable a daemon listener.

## Alternatives considered

A custom socket protocol duplicates framing and capability lifetime. Running queries on KJ would stall unrelated clients.

## Consequences

One schema defines calls in both directions. The optional build needs
matching host tools and target libraries. The N1 runs showed concurrent
progress and cleanup on Windows and Linux. Synchronous encoding still
uses loop time. Recheck ordering on library upgrades and verify other
bindings separately. Deployment and access control remain open.

## Related decisions and specifications

- [Identifier delivery](0020-identifier-only-query-results-and-on-demand-event-retrieval.md) and [database identity](0022-persistent-database-identity.md).
- [Local query RPC](../../openspec/specs/local-query-rpc/spec.md).
- [Protocol](../rpc-protocol.md) and [N1 evidence](../rpc-prototype-verification.md).
