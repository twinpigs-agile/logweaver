# Proposal

## Why

Phase 3A found implicit extent, lifetime and independence assumptions. Phase 3B left a public append and recovery case open. Shared synchronous fallback can block or interrupt a host even after successful repair, contrary to ADR 0002.

## What Changes

- **BREAKING** Reject unrepresentable whole windows on creation and open. Retain both 32-bit and 64-bit applications.
- Define borrowed view and copy contracts without adding work to normal appends.
- **BREAKING** Drop unavailable client recovery diagnostics silently. Keep daemon fallback, collision handling under ADR 0001 and the original operation result.
- Verify the public link failure and retry, local diagnostics and daemon policy with functional tests. Update both reliability reviews.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `logging-client` — target model, borrowed inputs, host isolation and retry.
- `configuration` — reject oversized totals.
- `storage-lifecycle` — reject unrepresentable files before mapping.
- `ring-storage` — extent and independent working ranges.
- `ring-reading` — live views, physical positions and copied cursors.
- `ring-snapshots` — independent snapshot destination and lifetime.
- `record-batches` — packed output lifetime and separation.
- `storage-recovery` — optional details and non-evicting local delivery.
- `daemon-hosting` — standalone recovery fallback.

## Impact

Client and daemon storage integration, internal headers, documentation and tests change. Existing collection fallback, synchronization, public signatures, ABI, v6 format, algorithms and dependencies stay intact. The project author approved the platform and diagnostic decisions for Phase 3C.
