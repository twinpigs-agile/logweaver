# Phase 2 reliability audit — Client failure isolation

Reviewed 2026-12-30 against [ADR 0002 — Client failure isolation](adr/0002-client-failure-isolation.md).
The author accepted the requirement. **The evidence supports partial
compliance.** The client reports errors and the ring can resume writing
after the interrupted writes examined here. The evidence does not establish
that every buffer access stays in bounds or that every diagnostic preserves
application progress.

## Implementation reviewed

Production sources at `b87815d` were unchanged during this audit. The scope
is the application's own LogWeaver mapping under the argument, lifetime,
extent and synchronization assumptions in ADR 0002.

- **Operation results.** The [client](../src/logger.cpp) translates insertion
  results and caught exceptions to public statuses. For example, a broken
  required link causes `append` to request recovery and return `storage_error`.
  The [C++ wrapper](../include/logweaver/logger.hpp) uses the same C boundary.
- **Bounds.** The [collection](../src/ringbuffer/ringbuffers.cpp) checks the
  selected index, descriptor extent and neighboring boundaries. The
  [ring](../src/ringbuffer/ringbuffer.cpp) limits counts by capacity and
  checks that a header fits at a stored endpoint. The
  [decoder](../src/ringbuffer/record.cpp) checks the header and total field
  length against the remaining bytes before returning a record view.
- **Termination.** In `RingBuffer::repair_impl` each physical scan advances by
  at least one byte, skips a complete frame or returns an error. The scan
  ends at a fixed boundary. Validation limits the record walk by the checked
  count. For each ring, `RingBuffers::repair` retries `recovery_failed` at
  most once with an exhaustive scan. Rechecking overlapping candidates can
  take quadratic work in ring capacity, as allowed by the
  [recovery specification](../openspec/specs/storage-recovery/spec.md).
- **Diagnostics.** [Storage::report](../src/storage/storage.cpp) requests a
  system write with eviction disabled and catches exceptions from that
  attempt. Both the fallback and the failed-repair path use synchronous
  standard-error output. The buffer's finite scan bounds do not bound the
  time spent on that output.

## Functional unit tests

All 12 cases below passed in the Windows Debug build under CTest with a
20-second limit per case. They use locally allocated buffers, synthetic
records and predefined states. Three cases were added during this audit.

| Buffer state | Unit tests | Observed result |
| --- | --- | --- |
| Complete record and shorter prefixes | [RecordTest](../tests/ringbuffer/test_record.cpp) · `ExactFit`, `TruncatedSource` | The exact span decodes and passes integrity checks. Every shorter prefix fails to decode. |
| Normal placement and invalid index | [RingBufferBoundaryTest](../tests/ringbuffer/test_ringbuffer.cpp) · `ExactFill` and [CollectionTest](../tests/ringbuffer/test_ringbuffers.cpp) · `PreflightAndReadOnlyViews` | A full ring wraps and evicts one record. An unknown ring returns `invalid_index` without changing storage. |
| Interrupted write with the last payload byte missing | [RingBufferBoundaryTest](../tests/ringbuffer/test_ringbuffer.cpp) · `PendingWriteWithIncompleteFinalPayload` (new) | The append returns `recovery_required` without mutation. Repair preserves the complete record. The next write uses counter 3 after reservation 2. Both bytes bordering the ring remain unchanged. |
| Tail leaves one byte too little for a header | [RingBufferTest](../tests/ringbuffer/test_ringbuffer.cpp) · `TailWithOneByteTooLittleForHeader` (new) | Even with a matching state checksum, the committed endpoint is rejected. A write reports `recovery_required`. Repair retains both records and writing resumes. |
| Inconsistent count, early cycle or bad closing link | [CollectionTest](../tests/ringbuffer/test_ringbuffers.cpp) · `DirectionalTraversalRejectsInconsistentStoredCount`, `ReciprocalCycleShorterThanStoredCount`, `InvalidClosingDistanceBlocksEvictionBeforeReservation` | Traversal stops with `corrupted_link`. The bad closing link also prevents an append from changing the buffer before repair. |
| Exhausted scan budget and repeated repair | [CollectionRecoveryTest](../tests/ringbuffer/test_ringbuffers.cpp) · `ExhaustedCrcBudgetPreservesGoodRecord` and [RingBufferTest](../tests/ringbuffer/test_ringbuffer.cpp) · `RepairIsIdempotent` | The first scan returns `recovery_failed` and collection repair retains the valid record. In the repeated-repair case the second repair leaves all bytes unchanged. |
| System ring full | [CollectionTest](../tests/ringbuffer/test_ringbuffers.cpp) · `FullSystemRingDeclinesDiagnosticWithoutEviction` (new) | The diagnostic returns `buffer_too_small` without changing any bytes. The next ordinary write succeeds with the next counter. |

## Limits of the evidence

The tests establish results and termination for these states. Unchanged
border bytes give evidence about writes at those boundaries and cannot
detect an out-of-range read. The cases observe ring errors directly.
Translation to public client statuses and the standard-error fallback lie
outside these buffer unit tests. Full compliance with ADR 0002 remains open.

## Phase 3A follow-up — 2026-12-30

The [local buffer access review](local-buffer-access-review.md) traces
extent checks from the mapping through ring selection, frames, recovery
and independent copies. It found no confirmed local bounds or termination
gap on the reviewed paths under the stated assumptions. Physical scans
advance within fixed intervals and collection repair permits one exhaustive
retry per ring. Borrowed views require stable storage and representable
pointer differences.

The wider review adds evidence beyond the 12 Phase 2 cases. Existing client
tests observe storage errors without reformatting and successful logging
after recovery. The tiny-system-ring test observes one fallback across two
verifications while preserving the ordinary record. The selected 242 tests
passed on rerun. Six additional local-buffer cases are proposed for Phase 3B.
Target size limits and diagnostic delivery remain open. The Phase 2 findings
above describe the evidence available at that stage.

## Phase 3B verification — 2026-12-30

The [Phase 3B results](local-buffer-access-review.md#phase-3b-verification--2026-12-30)
close all six specific unit test gaps identified in Phase 3A. B1–B3
confirm the expected responses at collection size, descriptor and count
boundaries. B4–B6 demonstrate preservation of complete records across a
partial field write, an interrupted wrap and a short repair-details span.
The exact-fit record test now also verifies the final field boundary.
Existing snapshot tests already cover exact and short outputs and the
lifetime of a copy after its source is destroyed.

The source review explains why the bounds and termination checks work.
The Windows Debug suite passed 344/344 tests. Under WSL on Linux x86-64,
the same 173 local container cases passed separately under ASan and UBSan
without runtime diagnostics. MinGW could not link either sanitizer runtime.
No implementation discrepancy was observed. These executions cover the
tested states and do not establish full compliance with ADR 0002.

Phase 3C still needs to address supported pointer widths and differences,
borrowed-view lifetimes, independent input and output buffers, and how
standard-error fallback after failed SYSTEM insertion fits the application
progress requirement. The public client recovery case for a damaged record
link remains distinct from the existing configuration-byte test.
