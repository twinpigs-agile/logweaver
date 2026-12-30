# ADR 0004 — Local client diagnostics

- **Date** 2026-12-30
- **Status** Accepted

## Context

Shared recovery reporting previously wrote to standard error while holding storage ownership. A host can redirect or close that stream. Output can block or interrupt the application. The author approved separate delivery policies in Phase 3C under [ADR 0002](0002-client-failure-isolation.md).

## Decision

Assume valid inputs and a stable accessible local mapping under existing synchronization. After actual repair attempt one non-evicting local SYSTEM report under the current lock. Preserve available details, tolerate preparation failure and discard an undeliverable report. On unsuccessful repair preserve the failure and retry contract. Client reporting must never initiate recovery, recurse, wait on external output or change the operation result, ownership release or signal policy.

The standalone daemon retains its own standard-error fallback and repeated recovery failure suppression. Its collector retains bounded collision reporting under [ADR 0001](0001-tolerate-event-identity-collisions.md).

## Alternatives considered

Keeping shared external fallback leaves host behavior dependent on an external destination. Suppressing daemon output removes operator feedback. A background queue adds lifetime, scheduling and allocation costs.

## Consequences

Clients can lose evidence of repair when SYSTEM is full or required information is unavailable. Application continuity and surviving events take priority. Hosts must use operation statuses for failure handling. No public API, format, ordinary write or synchronization change is required.

## Related decisions and specifications

- Superseded by [ADR 0005](0005-standalone-daemon-diagnostic-delivery.md) only for the standalone daemon's fallback destination. The client policy remains Accepted.
- [Client](../../openspec/specs/logging-client/spec.md) and [storage recovery](../../openspec/specs/storage-recovery/spec.md)
- [Daemon hosting](../../openspec/specs/daemon-hosting/spec.md) and [collection](../../openspec/specs/event-collection/spec.md)
- [Reliability audit](../reliability-audit.md)
