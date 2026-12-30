# ADR 0005 — Standalone daemon diagnostic delivery

- **Date** 2026-12-30
- **Status** Accepted

## Context

Phase 3C kept the daemon's standard-error fallback. Detached processes redirect that stream and a Windows service may have no console. Calling a slow destination inside recovery or collector reporting also delays other users of the storage mutex. The author approved this decision in Phase 3D.

## Decision

Ordinary daemon diagnostics use SYSTEM first. If unavailable, deliver once through inherited stderr in the foreground, local syslog on detached Linux and macOS, or Windows Event Log for both detached and service execution. Operational failures requiring operator attention still receive a direct report even when recorded locally. Keep startup replies, CLI responses and service status independent.

Release storage before any external diagnostic operation, including callbacks, early returns and constructor unwinding. Carry an independent bounded copy or numeric outcome across unlock. Preserve event order and failure suppression. Diagnostic loss is acceptable if both destinations fail. Never retry recursively, change a transaction or operation result, or evict survivors for recovery or collection reports. The client retains local-only delivery under [ADR 0004](0004-local-client-diagnostics.md).

## Alternatives considered

Unconditional stderr loses detached reports. Duplicating every event creates noise. Invoking platform functions under ownership exposes writers to external latency. A worker and queue add shutdown, memory and ordering costs without a delivery guarantee.

## Consequences

Synchronous reporting can delay the daemon after release. An owner needs space for one recovery outcome per acquisition and must keep the selected destination alive through shutdown. Long secondary messages can be shortened. No client dependency, background task, schema or CLI change is needed.

Assume accessible local storage under [ADR 0003](0003-supported-memory-model.md), compatible locks and local OS facilities. Administrators control filtering, retention and Windows source and message resources. API success cannot guarantee presentation. Normal execution does not install or configure services or event sources.

## Related decisions and specifications

- Supersedes only the daemon's unconditional standard-error choice in [ADR 0004](0004-local-client-diagnostics.md). Its client decision remains Accepted.
- [ADR 0002](0002-client-failure-isolation.md) protects application progress. [ADR 0001](0001-tolerate-event-identity-collisions.md) governs collision outcomes.
- [Hosting](../../openspec/specs/daemon-hosting/spec.md), [synchronization](../../openspec/specs/storage-synchronization/spec.md), [recovery](../../openspec/specs/storage-recovery/spec.md) and [collection](../../openspec/specs/event-collection/spec.md).
