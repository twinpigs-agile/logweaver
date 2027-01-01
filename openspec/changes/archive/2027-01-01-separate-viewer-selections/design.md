## Context

N2 conflates incremental progress, history and viewport order. Two service timers also wake an idle daemon.

## Goals / Non-Goals

Independent browsing and bounded payload reuse with immediate commit delivery. Keep the existing wire layout and leave graphical filtering decisions open.

## Decisions

- [ADR 0026](../../../../docs/adr/0026-viewer-selections-and-cache.md) extends caller-owned pages. Split cursors, keep a common origin and gate callbacks by logical, operation and viewport lifetime. Resolve the gap by joining ranges logically.
- Share an LRU with a database generation. Fetch unique misses and split only request-limit errors. A stale reply cannot displace the current viewport.
- Under [ADR 0025](../../../../docs/adr/0025-single-process-daemon.md) use one cross-thread fulfiller per pending wake and atomically check and arm under a mutex. Wake the service on generation changes. Keep the viewer deadline independent of RPC delivery.
- Coalesce demand for 500 ms by default. Rebase the deadline on each actual automatic start so a newer watermark observed before the first response cannot reuse an expired deadline. Hide the deadline during an operation or continuation and discard it when all observations are covered.

## Risks / Trade-offs

Cache charges exclude external references. An undetected fork requires explicit invalidation. A subdivided viewport can span several read snapshots. Join the service after waking it, without holding the publication lock.

## Verification

See [N2.1 verification](../../../../docs/rpc-n21-verification.md) for cases A–Z, publication interleavings, measurements and the regression matrix.
