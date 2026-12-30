# Proposal

## Why

A detached daemon loses standard error after readiness. Recovery callbacks and collector fallback currently perform external I/O while owning storage, so a slow destination can delay application writes.

## What Changes

- **BREAKING** Replace unconditional daemon stderr fallback with foreground stderr, local POSIX syslog and Windows Event Log for detached processes and services.
- Keep ordinary diagnostics local first and operator errors directly visible. Defer delivery past unlock, including constructor failure, without retrying a failed destination.
- Cover ordering, lifetime, unavailable destinations, mode selection and client regressions with isolated fixtures.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `daemon-hosting` — routing and lifecycle.
- `storage-synchronization` — release before external reporting.
- `storage-recovery` — owned results and suppression across recovery paths.
- `event-collection` — fallback and operator errors after transaction and storage boundaries.

## Impact

Explicit author approval covers a successor to the daemon fallback clause of ADR 0004. Preserve ADRs 0001–0003, client isolation, lock semantics, formats, CLI and dependencies. Ordinary client writes never need a daemon destination.
