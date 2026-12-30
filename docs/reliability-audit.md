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

## Phase 3C assessment

Reviewed 2026-12-30. This section gives the current assessment. Earlier
conclusions and the old fallback test describe their respective revisions.
[ADR 0002](adr/0002-client-failure-isolation.md) remains authoritative.
The author approved [representable local windows](adr/0003-supported-memory-model.md)
for both application widths and [local client reporting](adr/0004-local-client-diagnostics.md).
The [access review](local-buffer-access-review.md#phase-3c-implementation-and-evidence)
records the checks, test names, toolchains and residual limits.

### Implementation and environment

Assume a valid accessible mapping with stable extent, a compatible lock,
valid arguments and stable readable inputs through return. Live readers,
positions, iterators and records require their original synchronized bytes.
Keep independent outputs disjoint from the complete collection and all
preserved inputs. Copied cursors own no references. Snapshots and batches
borrow their own output through the last derived view.

The shared size calculation and both mapping backends enforce the minimum
format, size, signed difference and file limit for the entire window.
The ceiling is 2,147,483,647 bytes with a conventional 32-bit ptrdiff_t.
No serialized width, public signature, reservation or placement rule changed.
Client repair uses optional details and one local non-evicting SYSTEM attempt.
Only the standalone daemon installs external recovery callbacks and retains
collector fallback. Its bounded collision reporting still follows
[ADR 0001](adr/0001-tolerate-event-identity-collisions.md).

### Findings against ADR 0002

| Requirement and conclusion | Additional assumptions | Implementation guarantee | Functional unit tests | Compiler-assisted evidence | Limits |
| --- | --- | --- | --- | --- | --- |
| Correct result or error with continued operation. **Met for the reviewed paths.** | Supported API usage and functioning OS primitives | The public boundary translates errors. A required bad link fails before publication and marks recovery. Unrestorable identity blocks access and preserves retry. | Public link test observes unchanged bytes and a pending marker, then counters 1–3, SYSTEM 4 and append 5. C4 checks repeated failed access and recovery after restoration. | Both GCC runs exercised both scenarios and the configuration-byte case. | No guarantee of future successful writes while required state remains unavailable. |
| Validate offsets, lengths, indices and boundaries before use. **Met under the documented window and view contracts.** | One contiguous representable window and valid independent arrays | Whole-window checks precede mapping. Count and descriptor checks bound native conversions. Header and sum checks precede variable field access. Live links stay within checked geometry. | Numeric limits on x86 and x64, B1–B6, exact and short copies, destroyed-source snapshot and reused-source batch. | Both runs covered 174 container cases and the new size tests without reported memory or arithmetic errors. | Internal lifetime and whole-region separation are caller obligations. No multi-gigabyte allocation or exhaustive state enumeration. |
| Finite restoration or failure. **Met by the reviewed algorithm.** | Fixed extent, exclusive access and returning platform calls | Scans advance, use bounded candidate intervals and at most one exhaustive retry per ring. A failed operation passes the obligation to a later owner. | Interrupted writes, repeated repair, C1–C4 and the bounded scan cases complete with the expected results. | The same recovery cases completed under both runtimes within test timeouts. | The progress argument comes from control flow. A timeout alone proves no bound. Worst-case work remains quadratic. Lock wait and OS latency have no deadline here. |
| Diagnostics preserve host progress. **Met for the reviewed client policy.** | The application uses the client. Daemon reporting is separate. | No external client fallback or recursive logging. Optional preparation and insertion failures are contained. Underlying failure propagates. Existing guard release remains in force. | C1–C5 verify local delivery, silent loss, counters, preservation and retry. C6 verifies daemon fallback independently. | Both runs exercised C1–C5. C6 ran in Windows Debug. | Process lookup failure and every formatting exception were reviewed in code. Only missing metadata and optional allocation failure were directly induced for C5. |
| Stability before availability or speed. **Met for the reviewed trade-offs.** | Individual messages can be lost | Declined reports leave survivors and reservations intact. Invalid operations return errors. Normal writes gain no reporting dispatch, allocation or scan. | C2/C3, public retry and initialized allocation-count tests pass. | Both runs exercised the same client cases with allocation checks enabled. | No durability, scheduling, throughput or lossless delivery guarantee. |

### Verification and conclusion

Windows x86-64 MinGW Debug passed **353/353** including daemon tests.
Windows x86 MSVC Release passed **276/276** with the daemon disabled.
Separate Linux x86-64 WSL GCC ASan and UBSan builds each passed the same
**232/232** cases, including all 173 Phase 3B cases. Ordinary Windows x64
Release retained the two C exports and had no sanitizer flags or runtime
imports. No sanitizer option was added to normal builds.

The earlier platform, diagnostic and public link gaps are closed for the
reviewed implementation and stated assumptions. No remaining discrepancy
with ADR 0002 was identified in scope. The results do not certify every
interruption state, target or native synchronization ABI. Mixed-width
coordination, other operating systems and ARM64 need separate execution
before reporting those combinations as verified.

## Phase 3D follow-up

The external callbacks described in Phase 3C have been removed. Storage
now only returns an owned recovery outcome to an interested caller.
The daemon reports after release under
[ADR 0005](adr/0005-standalone-daemon-diagnostic-delivery.md).
The [client policy](adr/0004-local-client-diagnostics.md) and the earlier
evidence about client behavior remain applicable.
