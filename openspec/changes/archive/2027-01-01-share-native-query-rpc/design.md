## Context

The [Local protocol](../../../../docs/rpc-protocol.md) separates logical pages from delivery. Its test process serialized connections and polled SQLite per subscription.

## Goals / Non-Goals

Share a bounded pool across simultaneous viewers, preserve ingestion progress and support retry after genuine interruption. Integrate the actual daemon on explicit loopback only. No graphical UI, external connectivity or format change.

## Decisions

- [ADR 0025](../../../../docs/adr/0025-single-process-daemon.md) keeps the writer independent inside one process. Publish committed state into one synchronized slot. Fan out on KJ without holding its lock.
- [ADR 0023](../../../../docs/adr/0023-local-capnp-rpc.md) keeps generated objects on KJ. Dispatch one native chunk per fair turn. Discard abandoned results and reset damaged readers.
- [ADR 0024](../../../../docs/adr/0024-client-owned-rpc-pages.md) keeps provisional IDs and retry coordinates at the viewer. Fence outstanding pushes, acknowledge only completed intervals and invalidate a replaced tab or database.
- Reserve bytes through queued work and retained replies. Use an additive capability on bulk results to hold their reservation until release. A queue bound alone cannot cover completed replies.

## Risks / Trade-offs

Conservative admission can reject small requests under load. Application budgets exclude allocator and transport internals. SQLite progress callbacks cannot interrupt arbitrary blocking I/O. Drain connections before joining the pool. Recheck UUID and watermark on reconnect.

## Daemon integration

The daemon owns one optional RPC event-loop thread. It receives a new publisher for each writer lifetime. A successful store posts its watermark after commit. Closing the database invalidates that generation. Restart the server on the RPC thread, outside collection. Diagnose failures without changing readiness. Test the real foreground application, logging ABI, notifications, increments, payloads, ranges and shutdown in temporary homes.

## Verification

See the [N2 verification report](../../../../docs/rpc-n2-verification.md) for the regression matrix, observation limits, controlled cancellation, measured resource use and daemon timing.
