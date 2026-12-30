# ADR 0003 — Supported memory model

- **Date** 2026-12-30
- **Status** Accepted

## Context

The Phase 3A review identified an implicit assumption in live iterator offsets. Subtracting pointers into the same byte array requires a representable difference even when its unsigned size fits. The author approved a per-window representation limit for both 32-bit and 64-bit applications in Phase 3C.

## Decision

Require eight-bit bytes and the fixed-width integers used by the format. Check these at compile time. Support both 32-bit and 64-bit applications. For the complete contiguous window, including both collection edges and all rings, take the minimum of the v6 size range, SIZE_MAX, PTRDIFF_MAX and file representation limits (including INT64_MAX and the native file offset maximum). On conventional 32-bit targets this permits at most 2 GiB minus one byte.

Enforce this during size calculation, before file creation and before converting or mapping an existing length. Reject oversized files without changing them. Assume stable synchronized access under [ADR 0002](0002-client-failure-isolation.md). Separately supplied windows used for pointer differences must also fit the native difference range within a single live array.

## Alternatives considered

Pointer width alone would leave the signed range unspecified. Checking every record would repeat a guarantee established at the window boundary. Requiring 64-bit applications would exclude valid smaller windows.

## Consequences

The limit depends on the application. V6 retains fixed-width offsets and counters. A file created by a wider application may exceed a narrower reader’s limit. Sharing also requires compatible lock implementations and native ABIs. No per-record work is added. Architecture support does not certify a particular compiler, OS or dependency combination. Record tested combinations separately.

## Related decisions and specifications

- [Client failure isolation](0002-client-failure-isolation.md)
- [Client targets](../../openspec/specs/logging-client/spec.md) and [ring storage](../../openspec/specs/ring-storage/spec.md)
- [Configuration](../../openspec/specs/configuration/spec.md), [lifecycle](../../openspec/specs/storage-lifecycle/spec.md) and [synchronization](../../openspec/specs/storage-synchronization/spec.md)
- [Local buffer access review](../local-buffer-access-review.md)
