# Design

## Context

Storage can repair during open, verification or acquisition. A failed constructor has no enclosing object destructor. Collector and lifecycle reporting can follow a recovery within one operation. See [proposal](proposal.md).

## Goals / Non-Goals

Keep external latency outside storage and database work. Preserve startup replies, client isolation, ownership markers, v6 and persistence. No queue, installation or logging framework.

## Decisions

- Apply [ADR 0005](../../../../docs/adr/0005-standalone-daemon-diagnostic-delivery.md) to daemon delivery. It replaces only the external destination clause in [ADR 0004](../../../../docs/adr/0004-local-client-diagnostics.md). Keep the client silent under [ADR 0002](../../../../docs/adr/0002-client-failure-isolation.md) and retain the window contract of [ADR 0003](../../../../docs/adr/0003-supported-memory-model.md).
- Use operation-local output instead of callbacks in storage. Each acquisition runs at most one repair. Arm an independent daemon scope before taking ownership. Its destructor runs after the guard on normal exit or unwinding. Keep failed repair fields numeric until release. Copy undeliverable recovery text into a bounded array. The client needs no such buffer, allocation or dispatch.
- Keep an enclosing collector or lifecycle message separate. Attempt it locally under ownership and dispatch after the recovery scope drains. Retain [ADR 0001](../../../../docs/adr/0001-tolerate-event-identity-collisions.md) aggregation and commit ordering. Format outside the lock where possible.
- Hosts select a lightweight destination once per mode. Inject a capture sink for tests. Use local OS APIs without changing logging configuration.

## Risks / Trade-offs

- A blocked sink delays its caller → verify independent storage progress with synchronized participants.
- Failed construction or borrowed diagnostics → test unwinding and owned truncation explicitly.
- OS filtering or missing Windows resources → document deployment and distinguish routing from delivery evidence.

## Migration Plan

Rebuild the daemon and update detached log collection rules. No storage migration is needed.
