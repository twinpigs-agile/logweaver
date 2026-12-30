# Design

## Context

Recovery runs before access is granted and can run during open. The shared reporter also serves collector reconciliation and collisions. See [proposal](proposal.md).

## Goals / Non-Goals

Separate ownership of external reporting, make optional details expendable and define live and copied view boundaries. Keep v6, the ABI, marker transitions and constant-time operations unchanged.

## Decisions

- Apply [ADR 0003](../../../../docs/adr/0003-supported-memory-model.md) with shared byte and fixed-width checks. Bound partition totals and native file lengths before conversion or mapping using the most restrictive format, size, difference and file limit. Use explicit independent span preconditions instead of repeated checks. Live views require synchronization. Independent copies borrow their output only, avoiding shared ownership.
- Apply [ADR 0004](../../../../docs/adr/0004-local-client-diagnostics.md) under [ADR 0002](../../../../docs/adr/0002-client-failure-isolation.md). Return local insertion success. Supply optional nonthrowing callbacks at daemon open so even initial repair uses the correct fallback. Keep formatting of external output in the daemon. Global policy would couple independent owners.
- Keep detail allocation and formatting best effort under the existing lock. Preserve exceptions from repair itself. Keep collector fallback under [ADR 0001](../../../../docs/adr/0001-tolerate-event-identity-collisions.md). Normal writes gain no allocation, dispatch, lookup or scan.

## Risks / Trade-offs

- A narrower process cannot open every v6 file → reject an oversized file unchanged and test representative numeric limits.
- Lost repair evidence → retain all available fields when possible and test silent loss separately from failed repair.
- Accidental change to daemon output → exercise standalone reporting and collision fallback.
- Unchecked independent ranges → document caller obligations and retain existing overlap checks.

## Migration Plan

Rebuild on supported targets. Client operators should rely on returned errors and available SYSTEM records. Existing files require no migration. Reverting binaries would restore the old external output risk.
