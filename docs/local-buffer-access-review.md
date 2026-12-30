# Phase 3A — Local circular buffer memory access

Review of `e42a379` on 2026-12-30. The production sources are unchanged from
the [Phase 2 audit](reliability-audit.md). [ADR 0002](adr/0002-client-failure-isolation.md)
requires a correct operation or an appropriate error while the application
continues running. **No specific violation of local buffer bounds or finite
repair was established on the reviewed paths under the stated assumptions.**
This is a source review with functional evidence. It leaves conditions on
borrowed memory and addressable sizes, and does not establish full client
failure isolation.

The decisive distinction is between a span supplied by the owner and a
number decoded from that span. A matching checksum can support selecting
a copy. It cannot authorize a larger span. In particular, the fast path can
safely read a selected record without proving that all retained records
belong to a consistent history.

## Local memory model

The [storage guide](../src/storage/README.md) and
[serialized layout](../src/ringbuffer/storageformat.hpp) describe the v6
format. Intervals below are half-open, in **bytes**, relative to their own
parent. The owner supplies the mapping and caller buffers. Constants come
from serialized layouts. The remaining positions and lengths need the
checks in the next section.

```text
M   | Config Global Metadata Table | R0 R1 ... R(n-1) slack | Table Metadata Global Config |
R   | even state |                 data D                  | odd state |
D   | records, holes and wrap padding in physical order |
F   | 101-byte header | host | process | tag | message | format | blob |
```

Let N be the actual mapped length, n the checked ring count, E = 228 + 20n
the width of one collection edge, L the selected ring length and C = L − 120
its data capacity. Each trailing block uses the same byte order as the
leading block. The descriptor entries at both ends run in index order.

| Region | Parent and origin | Extent and condition for inclusion | Permitted use |
| --- | --- | --- | --- |
| M, complete storage | Application mapping, base supplied by `MappedFile::bytes()` or a test span | N from successful native mapping or owner, stable for the operation | Read and update under storage ownership, explicit format only |
| Fixed blocks | M, inward offsets 0, 104, 132 at either end | Config 104, Global 28, Metadata 96, require N ≥ 456 for both sides | Read, validate, publish or restore replicas |
| Descriptor tables | M, [228,E) and [N−E,N−228) | n entries of 20 bytes after the partition fit test | Decode offset, size, CRC. Write during format or reconstruction |
| R, one ring | M, absolute offset a from sizes or checked descriptor | [a,a+L) within [E,N−E), L ≥ 221. Unassigned slack stays outside rings | Access this ring's states and data, no use of slack for records |
| State slots | R, offsets 0 and L−60 | 60 bytes each, selected by slot 0 or 1 | Read copies independently, publish reservation and completion |
| D | R, offset 60 | C bytes before trailing state, C ≥ 101 on operational rings | Read, insert, invalidate, scan, relink and copy |
| F, one frame | D, local start p from endpoint, link, placement or scan | 101 ≤ f ≤ C−p. In a limited scan or copy also fit the remaining interval | Read one whole frame. Encode only in a reserved destination |
| Fixed header and links | F, offset 0 | Signature [0,8), four distance words [8,40), CRC [40,44), fixed payload fields [44,101) | Read fields, change paired distances, invalidate signature, publish CRC and signature |
| Variable fields | F, offset 101 then cumulative lengths | Four 16-bit and two 32-bit byte counts, total exactly f−101 | Borrow bounded text or binary views, copy from valid inputs |
| Input and scratch | Caller ranges, process cache, stack arrays or owned vectors | API sizes, layout constants or checked element counts, independent of stored pointers | Read fields through return, stage encoded headers, retain partition sizes, write repair details |
| Physical snapshot | Independent caller output, origin 0 corresponds to chosen D start | At most C bytes, length checked against output, one or two source runs | Write at acquisition, then validate and borrow unchanged bytes including holes |
| Packed batch | Independent caller output, origin 0 is first copied frame | Sum of whole frame sizes ≤ output length | Write contiguous runs, read only returned prefix by length |
| Collector scratch | Collector-owned byte array starting at its allocation base | Largest recorded capacity, acquisition uses current ring's checked capacity | Reuse after synchronous consumption of the previous snapshot |

## Established implementation invariants

- **I1 — Ownership.** Valid C/C++ ranges remain readable through the call.
  Live mapped views require a stable mapping and exclusion of mutation while
  borrowed. Storage outlives its guard. Reacquire views after changes to that
  ring. Keep copies alive and unchanged through consumption. This follows the
  [client](../openspec/specs/logging-client/spec.md),
  [lifetime](../openspec/specs/storage-lifecycle/spec.md) and
  [synchronization](../openspec/specs/storage-synchronization/spec.md) contracts.
- **I2 — Slices.** Before constructing a slice at x of length k in B bytes,
  establish x ≤ B and k ≤ B−x, or an equivalent bound. A suffix needs only
  the first inequality. For an end-relative block the inward offset plus its
  width must fit first. Layout members have constant offsets and widths
  within the checked header. Header helpers consume that width successively.
- **I3 — Partition.** `fits` requires n > 0, N ≥ 456 and
  n ≤ floor((N−456)/261), where 261 = 2×20 + 221. This bounds both tables
  before their construction. `required_size` also checks each actual L.
  `valid_table` starts at E, requires each next offset to equal the running
  end and each L to fit the remaining space before N−E. For single-ring
  access `checked_region` checks both descriptors, lower and upper limits
  and L before slicing. `region` checks adjacent boundaries or the first
  origin. Only full validation establishes the complete partition.
- **I4 — State.** The ring span determines C. `read_state` requires minimum
  size, a valid slot, signature, matching capacity, CRC, generation parity
  and count q ≤ floor(C/101). Empty states have invalid endpoints. Otherwise
  both starts are ≤ C−101, singleton status agrees with endpoint equality
  and the watermark covers q. `state` chooses the newest usable copy.
  An odd selection is pending. Full validation additionally requires the
  preceding odd generation and identical watermark.
- **I5 — Frames.** `decode` checks p before taking a data suffix.
  `read_record` requires the complete header, signature, severity and a
  representable total within its argument before binding one exact frame.
  Encoding checks all lengths, room and overlap before stores. A signature
  probe or invalidation alone needs only eight bytes. Payload CRC covers
  [44,f). Link complements, reciprocal geometry and chronological order are
  independent checks. See [event records](../openspec/specs/event-records/spec.md).
- **I6 — Movement.** Start and step must each be less than C for a circular
  transition. An invalid result is a sentinel, never a usable start.
  Recheck room for a header and decode the target before using its fields.
  A physical singleton has zero distances. Iteration uses endpoints and
  ordinals to stop. Whole-ring validation also accounts for one turn.
- **I7 — Publication.** Placement fixes the destination extent and surviving
  endpoints before reserving. Global reservation, odd local state, victim
  invalidation, frame insertion, reciprocal updates and even state are
  separate stages. A reserved counter can outlive its frame. See
  [insertion](../openspec/specs/event-insertion/spec.md) and
  [recovery](../openspec/specs/storage-recovery/spec.md).
- **I8 — Copies.** Check source and destination independently. Physical
  copies retain distances and need a backward proof before publication.
  Packed copies omit gaps and advance by complete frame lengths. Neither
  copy mechanism gives ownership of the caller's memory to a view.

## Memory access review

The source names below are relative to [src/ringbuffer](../src/ringbuffer/)
unless otherwise linked. Collection and live reader declarations are in
[ringbuffers.hpp](../src/ringbuffer/ringbuffers.hpp), including the forwarding
methods and the lifetime rules. Their implementations are in
[ringbuffers.cpp](../src/ringbuffer/ringbuffers.cpp) and
[ringiterator.cpp](../src/ringbuffer/ringiterator.cpp). Single-ring helpers
are in [ringbuffer.cpp](../src/ringbuffer/ringbuffer.cpp) and
[ringbuffer.hpp](../src/ringbuffer/ringbuffer.hpp).

Each classification applies to the operation in that row. **CONFIRMED**
denotes an established bound under I1. **CONDITIONAL** identifies an extra
caller or representation condition. **TEST COVERAGE GAP** marks a missing
focused observation of a supported bound. The other classifications appear
in the findings below. Test names identify the specific case in the linked
suite index under existing coverage. B1–B6 refer to the Phase 3B proposals.

### Mapping, primitives and collection

| Component | Function or source location | Operation | Enclosing local memory region | Position and extent sources | Established preconditions | Validation or invariant reference | Existing functional unit tests | Classification | Recommended follow-up |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Platform | [Windows](../src/platform/mappedfile_windows.cpp) and [POSIX](../src/platform/mappedfile_posix.cpp) `MappedFile::open`, `flush`, `close` | Map, expose, flush, release | File → M | OS base and actual length, requested creation size | File checks, positive representable length, successful mapping | I1, native size limits below | NeverReformatEmptyTruncatedOrMismatchedFiles | CONDITIONAL | Confirm supported address widths |
| Configuration | [config.cpp](../src/storage/config.cpp) `buffer_size`, `StorageConfig::parse` | Build sizes and routes | Local map, vector, eight-element arrays | Numeric settings, matched level index | Nonempty entries, checked scale, contiguous indices, all routes defined | I3, [configuration](../openspec/specs/configuration/spec.md) | RejectInvalidSizesIndicesAndOverflow, RejectMissingDuplicateAndInvalidRoutes | CONFIRMED | Retain size checks |
| Storage | [storage.cpp](../src/storage/storage.cpp) `staging_contents`, `create` | Inspect prefix, initialize and validate staging span | 228-byte local array or new M | Exact stream read or computed size | File minimum before prefix read, successful complete read, required size before create | I2–I3. Only the leading block is read in scratch | CleanupIsScopedToOneStorage, InterruptedCreationNeverPublishesPartialFile | CONFIRMED | Keep prefix and mapping distinct |
| Open | `Storage::Storage`, `Access::Access`, `verify` | Attach, recover, cache sizes, expose guard | M, sizes vector | Native span, checked n, each reader capacity + 120 | Ownership, recover on open or abandonment, supplied count equality before indexing or reserve and append | I1, I3–I4 | DefaultOpenNeverReformatsDamagedExistingFile, FailedOpenPassesRecoveryObligationToExistingOwner | CONFIRMED | Preserve guard lifetime |
| Client | [logger.cpp](../src/logger.cpp) `logweaver_write`, `append`, `invoke` | Construct inputs, touch, lock, translate results | Caller fields and selected M | API pointer/length pairs, process cache, page size | Severity, nonempty pointers and individual widths checked before views, caller provides lifetime | I1, I5. Touch is not a readability check | RejectInvalidArgumentsBeforeLazyInitialization, LoggerTouchesAllCallerFieldsBeforeLocking | CONDITIONAL | Document stable input ranges |
| Binary | [binary.hpp](../src/ringbuffer/binary.hpp) `HeaderLayout`, `read_integer`, `write_integer`, `read_header`, `write_header`, `read_at`, `write_at` | Fixed reads, writes and advancing subspans | Fixed block, frame or scratch | Layout order, fixed member widths, constant offsets | Callers supply a complete block, descriptor, state, record header or separately checked signature | I2–I5. No alignment-dependent integer dereference | FieldOffsets, UnalignedAddress, LittleEndian | CONFIRMED | Keep helpers behind checked callers |
| Binary | `as_blob`, `touch_memory`, `overlaps`, `store_bytes`, `Crc32::append` | Views, page samples, range comparisons, copies, CRC | Each supplied span | Byte count, page stride, one-past endpoints, masked table index | Valid ranges, non-overlapping transfers, no empty touch, index ≤ 255 | I1–I2, arithmetic below | EmptySingleByteAndExtremeStrides, AlignedUnalignedAndMultiplePages, Overlap, StandardVector | CONDITIONAL | Keep independent transfer buffers |
| Format | [storageformat.hpp](../src/ringbuffer/storageformat.hpp) `block`, `table`, [ringbuffers.cpp](../src/ringbuffer/ringbuffers.cpp) `read_config`, `configuration`, `decode` | Form edge views, probe versions, read config | M | Fixed widths then stored n | Both fixed sides fit before even the legacy probes, total equals N, count fits, generation and mapping valid | I2–I3. Normal use requires equal copies | RejectShortVersionFourConfigurationAtEitherEdge, UnknownHeaderVersionsAreNotRepaired | TEST COVERAGE GAP | B1 for exact thresholds |
| Format | `required_size`, `initialize`, `make_config`, `configure`, `publish` | Calculate partition, retire identities, serialize and initialize | M, local layout arrays, R | Supplied sizes, running offsets, copy index 0 or 1 | Required total ≤ N, sizes disjoint, routes valid, UUID and clock valid, generation available | I2–I3. Metadata body precedes its signature | RejectBeforeMutation, MinimumUnalignedAndRelocated, ReformatNeverAttachesOldRecordsToNewIdentity | CONFIRMED | Preserve publication order |
| Metadata | `select_metadata`, `checked_metadata`, `metadata`, `severity_mapping`, `update_clock` | Select, compare or publish identity and time | Two fixed metadata blocks and local copies | Slot 0 or 1, fixed 96 bytes | Fixed fit, compatible identity and fingerprint, valid frequency and generations | I2–I3. Only compatible clock generations may differ in repair | ClockGenerationsPreserveIdentityAndRecordBytes, MissingOrConflictingIdentityIsNeverReplaced | CONFIRMED | No change |
| Counters | `watermark`, `unsupported_counter`, `counter`, `advance_counter`, `reserve` | Read or publish two 28-byte blocks | M | Fixed slots and caller floor or next value | Fixed fit before read, agreement for normal advance, format or checked collection before reserve | I2, I7. Counter never supplies a byte offset | GlobalCopiesAndOverflow, AdvancingGlobalCounterSurvivesInterruptedPublication | CONFIRMED | Keep overflow separate from geometry |
| Selection | `size`, `buffer`, `total_count`, `write_impl`, `checked_region`, `region` | Index route and descriptors, form ring views | Tables, eight routes, M | Requested index or validated severity route, stored a and L | Valid severity before array lookup, index < n before 20×index, both copies checked before subspan | I3. Totals use checked addition | ValidateAllMappingIndicesBeforeMutation, PreflightAndReadOnlyViews, RejectWrongFallbackAndOverlap | TEST COVERAGE GAP | B2 for end boundary |
| Validation | `table_checksum`, `valid_table`, `RingBuffers::validate` | Walk descriptors, compare replicas, open each ring | Tables then M | Fixed 20-byte stride, first 16 bytes for table CRC, descriptor extents | Full table geometry and equal replica precede direct ring subspans under exclusion | I1–I4 | ConfigurationLossAndVersion, GlobalWatermarkCannotLag | CONFIRMED | Keep full walk off ordinary write path |

### Rings, records and live reads

| Component | Function or source location | Operation | Enclosing local memory region | Position and extent sources | Established preconditions | Validation or invariant reference | Existing functional unit tests | Classification | Recommended follow-up |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Ring layout | [ringbuffer.cpp](../src/ringbuffer/ringbuffer.cpp) `data`, `capacity`, `initialize` | Slice data, retire old signatures, initialize slots | R and D | Actual span, fixed 60-byte sides, possible header starts | Both data overloads reject L < 120 before subtraction. Formatting needs L ≥ 221 and scans only through C−101 | I2, I4–I5 | TooSmall, MinimumSize, InitializeDoesNotResurrectRecords | CONFIRMED | No change |
| State | `unsupported_state`, `read_state`, `state`, `write_state`, [RingHeader::offset](../src/ringbuffer/ringbuffer.hpp) | Probe versions, decode or replace a slot | R, 60-byte scratch | Constant slot, parity or generation modulo two | Minimum checked in read or enclosing validate, repair, format or write before first/last and stores | I4. Version probe reads only in fixed states | DestroyNewestState, TailWithOneByteTooLittleForHeader, DestroyBothStates | TEST COVERAGE GAP | B3 for unusable copies |
| Records | [record.cpp](../src/ringbuffer/record.cpp) `encoded_size`, `write_record`, [LogEntry::fields](../src/ringbuffer/record.hpp) | Size, copy fields, seal frame | Caller fields → F | Six field lengths, cumulative output suffix | Width limits, checked addition, total fits, all fields disjoint from output, skip empty stores | I1–I2, I5. Zero signature during construction, CRC then final signature | ExactFit, InsufficientDestination, Overlap, EmbeddedNulls | CONFIRMED | Keep validation before first write |
| Decoding | `has_signature`, `read_record`, `Record::field`, `text`, individual accessors | Read header and borrow field views | D suffix, batch or snapshot → F | Layout offsets, header lengths and reverse tail lengths | Eight bytes for signature, 101 for fields, total checked before narrowing, text checks remaining extent, blob checks length | I2, I5. Iterator construction from raw spans uses previously checked frames | TruncatedSource, RejectsOversizedFieldLengths, RawContainsExactlyOneIndependentRecord, ViewsReferToOriginalMemory | TEST COVERAGE GAP | B4 for mixed-field recovery |
| Integrity | `check_payload`, `check_integrity`, `invalidate_record`, `update_prev`, `update_next` | CRC and fixed writes | F or checked signature prefix | Constant offsets 0, 8, 16, 24, 32, 40, 44 | Bound frame before CRC, re-decode before distance writes, signature width before invalidation | I2, I5. CRC excludes mutable links | UpdateLinksChangesOnlyLinks, BrokenLinksPreservePayload, InvalidateOnlySignature | CONFIRMED | Keep extent separate from integrity |
| Placement | `RingBuffers::write_impl`, `RingBuffer::write_impl` phases 1–2 | Route, decode tail, calculate destination and preflight victims | M, R, D | Route or explicit index, declared endpoints, decoded tail size, new encoded size | Configuration and identity, matching counters, local state usable, fits C, target overlap checks, generation room | I3–I7. Public entry and time-base output are local. No calls into a database | SharedRingsPreserveSeverityAndGlobalOrder, InvalidClosingDistanceBlocksEvictionBeforeReservation, ExactFill | CONFIRMED | Preserve O(1 + evictions) link work |
| Eviction | `write_impl` phases 1 and 3, `invalidate` | Select prefix and clear victim signatures | D | Original first, checked successor chain, number retired | Each conflict removes one from q or empties ring. Victim is decoded again before slicing for invalidation. Next position requires its own decode before use | I4–I7. Save following offset before retiring current frame | MultipleEvictions, CompleteEviction, ReservationAppendWrapAndEviction | TEST COVERAGE GAP | B5 for interrupted wrap |
| Insertion | `write_impl` phases 4–6, `link` | Write contiguous frame, update neighbors, publish state | D and R slots | Planned position, size, head and tail or scan positions | End placement fits or starts at zero. Surviving head and tail decoded in preflight. Repair checks both endpoints before either subspan | I4–I7. Each link writer also checks framing | WriteAfterHole, RepeatedWrap, DamagedBothLinks | CONFIRMED | No extra full scan |
| Direct reads | `decode`, `read`, `valid_links`, `first`, `last`, `next`, `prev`, `from_end`, `find_after` | Follow circular links or search from tail | D | Valid live position, checked state endpoints, link distances | Bound before slice, complement and reciprocal checks, count-limited searches. Physical next/prev accept a live position from this ring | I1, I4–I6. Direct navigation does not certify payload CRC | ForwardTraversal, ReverseTraversal, FromEnd, RejectMalformedDistancesEvenWithMatchingInverse | CONDITIONAL | Document same-ring provenance |
| Native ranges | [ringiterator.cpp](../src/ringbuffer/ringiterator.cpp) `select_state`, `state_field`, `open`, `seek`, `step`, operators | Cache slot, reread fixed fields, bind current span | R and D | Validated slot and member offset, checked target and ordinal | State selected before field lookup, bounded q, nonempty current before movement, reciprocal links and counter direction | I1, I4–I6. Failure clears current and retains error. Failed use can throw internally | DirectionalTraversalRejectsInconsistentStoredCount, ReciprocalCycleShorterThanStoredCount, CorruptionStopsAtInteriorSubrangeBounds | CONFIRMED | Keep failure distinct from ordinary end |
| Cursor | `offset`, `cursor`, `resume`, `after`, `unread_count` | Convert view to offset, try hint, count or search | D | Same-span pointer difference, cursor counter and optional offset | Live frame or sentinel, endpoint or interior tests, decode and match before trusting interior hint, reciprocal advance or counter fallback | I1, I4–I6. Offset subtraction needs representable difference | CursorSurvivesWrapThenFallsBackAfterEviction, InterruptedRepairNeverResumesInsideDiscardedChain | CONDITIONAL | Confirm pointer-difference limit |

### Recovery, copies and diagnostics

| Component | Function or source location | Operation | Enclosing local memory region | Position and extent sources | Established preconditions | Validation or invariant reference | Existing functional unit tests | Classification | Recommended follow-up |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Ring validation | `RingBuffer::validate` | Check frames, CRCs, chronology and closure | R, D | Selected state, q, successive checked links | I4 before first decode. Compare size and steps with remaining turn before advancing. Check last and closing link at q | I4–I6, [ring storage](../openspec/specs/ring-storage/spec.md) | CounterOrderingIsLocal, RejectMalformedDistancesEvenWithMatchingInverse | CONFIRMED | Preserve one complete walk |
| Ring recovery | `repair_impl`, `ScanBudget::consume` | Locate newest complete survivor and test rotation | D | Physical index starting at zero, C from actual ring | Minimum before subtracting header, decode within suffix, fit before CRC charge, complete positive-counter candidates only | I4–I5. No dependency on damaged links for scan progress | ValidRecordInsideBlob, ExhaustedCrcBudgetPreservesGoodRecord | CONFIRMED | B4 |
| Reconstruction | `repair_impl` scan lambda, `link`, `write_state` | Rebuild around newest frame, retire discarded signatures, restore slots | Two D intervals, R | Newest start and checked size, then local scan positions | Interval contains header before suffix construction. Discard store touches only current byte. Relink checked positions. Revalidate after publication | I2, I4–I7 | RepairWrappedRingWithHoles, OnlyPendingReservationSurvivesRepeatedRepair, RepairIsIdempotent | CONFIRMED | B5 |
| Collection repair | `RingBuffers::repair`, `configure`, `reserve` | Select authoritative partition, copy opposite table or rebuild, repair rings | M, two tables, R | Validated copy or supplied original sizes, checked n | Identity and fingerprint match, disjoint tables by I3, fallback size and overlap checked before use, region checked in each pass | I2–I4, I7. Final collection validation required | LostMappingRequiresOriginalFallback, TornRepairOfWholeFrontEdge, MultipleDamagedRingsAndHoles | CONFIRMED | Keep one exhaustive retry |
| Repair details | `repair_count`, `RingBuffers::repair`, `Storage::recover` | Size and fill optional result array | Independent vector or caller span | Max of fallback length and readable counts, index per repaired ring | Vector resize before use, output disjoint from M, store only when index < details.size(), report loops over allocated elements | I1–I3. Storage supplies separate vectors | MultipleDamagedRingsAndHoles covers totals, TinySystemRingUsesFallbackWithoutTriggeringAnotherRepair covers reporting | TEST COVERAGE GAP | B6 for short result span |
| Packed output | `copy_after`, `copy_by_counter`, `copy_from` | Pack whole frames, merge contiguous runs | D → caller output | Checked iterator spans, remaining byte and record limits | Reject ring overlap first, subtract checked lengths from space. Merge only adjacent addresses. Forward path accounts for pending run before flush | I5–I6, I8 | WholeRecordsOnlyAtEveryDestinationBoundary, TwoRunsSeparatedByHoleAtExactCapacity, RejectsAliasingBeforeAnyWrite | CONFIRMED | Preserve complete-prefix semantics |
| Packed input | [recordbatch.hpp](../src/ringbuffer/recordbatch.hpp) `iterator::read`, `operator++`, `validate` | Decode remaining prefix, advance by serialized size | Batch | Caller prefix, then exact f | Non-end iterator, stable copy, f ≤ remaining. Bad framing sets error and empty suffix | I1, I5, I8. Validation adds CRC and counter checks | BatchUsesLengthsEvenWithBrokenPhysicalLinks, PackedBytesSurviveSourceReuseAndRetainPhysicalLinks | CONFIRMED | Use returned byte count |
| Acquisition | [ringsnapshot.cpp](../src/ringbuffer/ringsnapshot.cpp) `RingReader::snapshot_after` | Choose interval and copy at most two runs | D → caller output | Endpoints, tail extent, optional hint, actual destination size | Disjoint before early exit, I4 before geometry, bounded tail before length, full destination fit before stores | I5–I6, I8. No decode at hint | HintInsidePayloadNeverBecomesATraversalRoot, ExactSizeOrNoWritesEvenAcrossWrap, InvalidTailAndStateDoNotTouchDestination | CONFIRMED | Keep O(1) selection |
| Snapshot validation | `RingSnapshot::validate` | Walk backward to boundary and publish unread suffix | Copied prefix and original geometry | Local tail, limit, skipped distance, remaining count | Local interval from acquisition, physical fit separately checked, predecessor fits local prefix before subtraction or coverage request | I4–I6, I8 | StaleOverwrittenHintRequiresFullCoverage, BadLinksBoundsAndCounterOrderNeverPublishAPrefix, CorruptionInFullCopyNeverRequestsMoreCoverage | CONFIRMED | Keep missing coverage distinct |
| Snapshot iteration | [ringsnapshot.hpp](../src/ringbuffer/ringsnapshot.hpp) `unread`, `BasicIterator::seek`, `move` | Rebase, follow validated distances both ways | Unread suffix | Published first ≤ last, local start, bounded step | Empty before successful validation, offset < span size before slice, step fits to either endpoint, dereference only valid positions | I1, I8. Caller keeps copy stable | InclusiveBoundaryCounterGapsAndIterators, DestroyedStorageBeforeValidationAndIteration | CONDITIONAL | Preserve copy lifetime |
| Collector | [collector.cpp](../src/daemon/collector.cpp) constructor, `acquire`, `snapshot`, `restore`, `collect_once` | Allocate once, reuse across rings | Descriptor vector and largest scratch buffer | Nonzero n, sorted capacities, checked current index and capacity | Resize before indexing, nonempty before back, allocation ≥ current capacity, synchronous consumer before reuse | I1, I8, [collection](../openspec/specs/event-collection/spec.md) | CapacityOrderEmptyPassAndOneReusableBuffer, DatabaseCanLockAndOverwriteSourceDuringStore | CONFIRMED | Keep validation outside lock |
| Diagnostics | `Storage::recover`, `Storage::report`, `RingBuffers::write_system` | Construct local entry, attempt no-eviction insert | Owned text and selected system R | Process metadata, message view, persisted system route | Existing ownership, checked metadata, normal encoding and placement with eviction disabled. Failure does not recursively request repair | I1, I3–I7 | FullSystemRingDeclinesDiagnosticWithoutEviction, TinySystemRingUsesFallbackWithoutTriggeringAnotherRepair | CONFIRMED | Delivery policy deferred to 3C |

### Caller checks that carry through helper calls

- The [C++ wrapper](../include/logweaver/logger.hpp) passes lengths through
  the [C ABI](../include/logweaver/logger.h). The client builds a local
  entry before `write_current` fills its time base. The collection checks
  fields against both fixed edges, the selected ring checks its entire span,
  and the encoder checks the actual output frame. The collection's reservation
  argument is the checked M. A direct ring write passes an empty reservation
  and uses the local counter instead.
- For `invalidate`, the immediately preceding successful `decode(victim)`
  establishes the position. For `write_state`, the minimum-size checks in
  initialization, insertion and repair dominate the end-relative store.
  `unsupported_state` is called only after the same minimum check.
- The [severity helpers](../src/severity.hpp) bound the index used for the
  eight-element array. The selected route is separately bounded by n.
  Selection of a valid ring never establishes that a cursor points to a
  complete record. In particular, live resumption checks an interior hint,
  whereas snapshot acquisition uses only its geometry.
- The [storage guard](../src/storage/storage.hpp) keeps a reference to the
  collection. The owner keeps the mapping. The guard and its readers do
  not extend the mapping lifetime. Initial open always verifies, while an
  ordinary acquisition relies on the existing ownership protocol and checks
  only the parts needed by the requested operation.

## Arithmetic and type conversions

| Calculation | Reason the result fits before use | Classification |
| --- | --- | --- |
| Native size → N | Windows checks creation against signed `LONGLONG`, POSIX against `off_t`. Existing lengths must be positive and ≤ `SIZE_MAX` before conversion. INI scaling uses a division bound before multiplication by 1, 2¹⁰, 2²⁰ or 2³⁰ and limits total to `INT64_MAX`. | CONFIRMED |
| Table and ring offsets | I3 bounds n before conversion to `size_t`, 20n, 2E and any 20i for i < n. Required size accumulates only L ≤ min(UINT64_MAX,SIZE_MAX)−total. Descriptor selection checks a ≤ N−E before subtracting a, then L ≤ N−E−a before narrowing. Recovered capacity + 120 reconstructs L. | CONFIRMED |
| Routes, counts and arrays | Eight valid severities index eight routes, each stored route < checked n. q ≤ C/101 bounds ordinals even on 64-bit spans, leaving room for signed 64-bit ±1 and relative indices. Snapshot count converts after that bound. Total count checks remaining integer space. Recovered and discarded totals are bounded by sums of disjoint ring capacities in minimum frames. | CONFIRMED |
| Record sizing | Encoding adds only lengths ≤ `SIZE_MAX − accumulated`. Decoding starts in uint64 and the maximum v6 sum is 101 + 4×65535 + 2×4294967295 = 8,590,196,831. Comparison with the actual suffix precedes narrowing. Host, process and tag prefix sums fit 32 bits. Format plus blob is computed in 64 bits and checked before subtraction. | CONFIRMED |
| Page samples and overlap | Nonempty input gives last = length−1. Add stride only if below last−offset, otherwise select last. Zero stride exits. `overlaps` uses ordered comparisons of starts and one-past ends of valid, nonempty spans. Owned layout arrays and distinct source/destination ranges justify byte copies. | CONDITIONAL |
| Distances and wrap | For x,y < C, use y−x if y ≥ x, otherwise (C−x)+y < C. For s < C, forward splits at C−x, backward at x. Only the nonwrapping branch adds x+s. Larger inputs return the invalid sentinel. `valid_links` checks next < C before C−next. Validation subtracts only a traversed distance still below C. | CONFIRMED |
| Placement | Tail start + decoded size ≤ C. New size ≤ C. Wrap when size > C−end, else end+size ≤ C. Thus the conflict test and final destination use bounded sums, including exact fill. Eviction decreases q, so original minus remaining cannot underflow. | CONFIRMED |
| Generations and counters | Global, clock and format increments check exhaustion. Local write and rebuilding reserve room for two generation steps. An already pending generation needs only completion. A selected even generation is newer than a usable odd backup, so the backup increment in validation fits. Signed clock correction is bit-cast and never indexes memory. | CONFIRMED |
| Packed runs | Forward maintains flushed + pending ≤ destination length. A backward direct copy deducts each complete frame from available space before merging adjacent spans. At most two runs are stored directly. Each run stays within D by adjacency, even when the next run wraps. | CONFIRMED |
| Snapshot rebasing | Let d = distance(head,tail), k = skipped distance. A chosen hint satisfies 0 ≤ k ≤ d. Tail size t ≤ C−d, local tail j = d−k and length j+t ≤ C. First transfer is min(length,C−start). Remainder ≤ start. In validation 0 ≤ local < limit ≤ length and k+local ≤ d. Require step ≤ local before subtracting. The lower bound (remaining−1)×101 is evaluated only with remaining positive and ≤ C/101. | CONFIRMED |
| Alignment, padding and differences | Serialized fields use byte transfers, little-endian shifts and layout sizes, with no rounding to native struct alignment. There is no alignment padding between records. Wrap padding is counted in distance. `BasicIterator::offset` subtracts pointers in the same D before conversion to uint64. That difference must fit `ptrdiff_t`. | CONDITIONAL |

The [project overview](../README.md) names Windows, Linux and macOS. The
[MinGW profile](../profiles/mingw15) targets x86-64. The arithmetic above
covers 32- and 64-bit `size_t` with 8-bit bytes and the declared fixed-width
integer types. It does not depend on the width of `long`. On 64-bit Windows
and POSIX with signed 64-bit file offsets and pointer differences, the file
length cap also bounds every intra-mapping difference. On an ABI with
32-bit differences and larger file offsets, fitting `size_t` alone does
not imply that bound. The same distinction applies to standalone
caller-supplied spans and range operations that compute pointer differences.
No narrower-ABI support promise was inferred from portable format widths.

## Intermediate buffer states

These conclusions concern access to bytes in the application's own stable
buffer. Full validation, normal access and salvage have different stopping
rules. A return from one is evidence only for the work it performs.

| Predefined state | First applicable bound and resulting behavior | Classification |
| --- | --- | --- |
| Header present, body ends beyond available bytes | I5 rejects the frame before field views or CRC. A required undecodable tail yields `corrupted_record`. Repair advances past the candidate. | CONFIRMED |
| Variable field partly persisted but allocated extent intact | I5 bounds the whole declared frame. Bytes can still decode structurally. A payload CRC mismatch prevents acceptance in validation or salvage. Navigation deliberately omits CRC. | CONFIRMED |
| Counter reserved without completed record | I4 bounds either selected slot. Pending state blocks ordinary insertion with `recovery_required`. Repair considers available local and global watermarks independently of surviving records. | CONFIRMED |
| Earlier completed state or disagreement between copies | `state` can select an older usable even copy. Its geometry is checked independently. A missing or mismatched backup fails full validation. A lone valid odd copy is pending. Both unusable yield no state. | CONFIRMED |
| Configuration or identity copies disagree | Read only fixed fields until I3. Repair needs a compatible identity and matching table or validated original fallback. Conflicting identities prevent attachment. | CONFIRMED |
| Count disagrees with history | I4 rejects impossible counts. For plausible counts, endpoint, ordinal, order and link checks stop disconnected traversals. A fast count alone reads declared state. | CONFIRMED |
| Endpoint near the end | At C−101 a header fits, then I5 still checks its payload. One byte later the state endpoint fails I4. No implicit split header is read across wrap. | CONFIRMED |
| Links reflect different stages | Complement checks alone are insufficient. I6 checks movement, then the target and reciprocal transition. Physical repair can recover valid payloads independently of old links. | CONFIRMED |
| Interrupted wrap or eviction | I7 distinguishes surviving reservations from complete records. Scans never extend a frame across the physical end. Already retired records can be lost. An unmodified ring retains its own history. | CONFIRMED |
| Interrupted repair | Each invocation reselects bounded regions and rescans or validates. A surviving pending reservation protects its floor. Repeated interruption does not guarantee eventual success. | CONFIRMED |
| Partial physical copy | I8 distinguishes a required predecessor before the copy from an impossible step. The former yields `full_snapshot_required`, the latter corruption. Neither publishes an unread prefix. | CONFIRMED |
| Logical freshness after every replica reverted to older valid bytes | Checks establish the extents present now. Lost history cannot be reconstructed solely from agreeing older copies. [ADR 0001](adr/0001-tolerate-event-identity-collisions.md) addresses collection after counter reuse. | UNRESOLVED |

## Recovery termination

The bounds below apply to **one invocation** with stable bytes except for
its own writes. Progress in a loop does not imply a deadline for acquiring
a lock, performing I/O or completing a future call.

| Loop or retry | Progress, bound and stopping result |
| --- | --- |
| Binary layout, checksums, comparisons | Header visits use fixed member and array counts. Byte conversion uses fixed widths. CRC visits each byte of the supplied slice once with a fixed number of bit groups. Equality and block copies consume bounded spans. |
| Configuration, identity, counters and states | Two edge or slot probes, eight route entries. `table_checksum` consumes 20 bytes per iteration. `valid_table`, `configure`, `make_config`, `total_count`, discovery and partition sizing walk n or a finite caller vector. Invalid bounds return before an affected slice. |
| Formatting | For C ≥ 101, `initialize` visits possible starts 0 through C−101, advancing one byte. A signature is cleared only within that suffix. |
| Collection validation | Each iteration removes one descriptor from the verified 20n-byte table. Each ring is validated once, with early exit on error. No collection-wide record merge. |
| Ring validation and searches | Validation uses at most q decodes. Bad extent, order, CRC, link or closure returns an error. Each nonfinal distance also consumes part of one turn. `from_end` and `find_after` use index < q or q iterations. Native searches move monotonically between bounded ordinals or fail. Packed copying additionally consumes at least 101 bytes per frame or stops at a limit. |
| Placement and invalidation | A conflicting head is removed and q decreases, or the singleton is removed, or preflight exits. The separate invalidation pass has exactly the computed victim count as its upper bound. Failure to decode a victim requests recovery. |
| First repair scan | `repair_impl` stops when fewer than 101 bytes remain. No signature, incomplete frame, zero counter or failed payload check advances one byte. A survivor advances by its entire checked size. Ambiguous rotation or repeated counters fail before relinking. |
| Second repair scan | At most two disjoint ranges, [newest+size,C) then [0,newest). Each step advances by one or a whole checked frame, or returns failure. A rejected payload can have its signature's first byte cleared. Each relink performs bounded fixed-field work. If no frame survives, both ranges are skipped. Final state publication and validation do not recurse. |
| CRC budgets | Each `ScanBudget` starts with C bytes and three further capacity allowances. One budget for discovery and one shared by both reconstruction intervals. Each charge ≤ C, so a refill subtracts only the unpaid part. Exhaustion returns `recovery_failed`. No multiplication by 4 is required in the implementation. |
| Collection repair | Two candidate tables, at most one reconstruction or replica copy, one n-ring watermark pass, one n-ring repair pass, two global restores and final validation. For each `recovery_failed`, retry that ring once exhaustively. Other errors propagate. Exhaustive scanning still consumes at least one position per iteration, with at most C bytes of CRC work per start per pass. Worst-case byte work is O(Σ Cᵢ²), permitted by the specification. |
| Storage and diagnostics | `recover` validates, invokes collection repair at most once, advances the floor if needed and reports once on the repair path. Detail formatting visits a finite vector. A failed system insert does not reenter repair. Failed ownership completion leaves work for another call. |
| Snapshot and batch validation | Backward validation decrements remaining from q and either stops at the boundary, fails or reduces local by at least 101. A full copy has k=0 so a geometrically admissible predecessor cannot require more coverage. Batch iteration consumes f ≥ 101 bytes or ends with an error. |
| Collector retries | Constructor configuration retries once after verification. `snapshot` can replace a partial copy with a full one. After a failed attempt it verifies live storage, retries with an invalid offset once, then propagates persistent failure. Under the full-copy invariant this is at most three acquisitions. No cursor is committed on failed validation. |

**CONFIRMED** for finite local work under I1–I8. The exhaustive fallback has
a higher cost than a budgeted pass. That cost alone gives no reason to
change salvage semantics.

## Existing functional unit test coverage

The test names in the matrix are searchable in these files. The examples
below separate observed results from the more general source arguments.

| Suites and source | What the assertions demonstrate |
| --- | --- |
| [LoggerTest](../tests/client/test_logger.cpp) | `LoggerTest.DamagedStorageReturnsErrorWithoutReformat` observes `storage_error` on initialization with zero and seven bytes and on write with seven bytes. File lengths stay unchanged. This covers opening, including the zero-size rejection before a usable mapping exists. |
| [LoggerTest](../tests/client/test_logger.cpp) | `LoggerTest.FailedWriteRequestsRecoveryForNextCaller` changes the leading **configuration** byte after a successful write. The next write returns `storage_error`, then the following one succeeds. Validation passes, system counter 2 precedes final counter 3 and two ordinary records remain. This does not directly exercise a damaged record link at the public boundary. |
| [StorageTest and TouchMemoryTest](../tests/storage/test_storage.cpp) | `StorageTest.TinySystemRingUsesFallbackWithoutTriggeringAnotherRepair` uses a minimum system ring and a 4096-byte second ring. Two verifications yield one captured repair fallback. Subsequent ownership is normal, validation succeeds, the counter stays at 1 and the message survives. This observes one available output stream only. Other cases cover page sampling, staging, opening and repeated recovery. |
| [StorageConfigTest](../tests/storage/test_config.cpp) and [NamedMutexTest](../tests/platform/test_namedmutex.cpp) | Configuration limits and ownership transfer support I1 and I3. They do not examine individual record extents. |
| [RecordTest, RecordLayoutTest and RecordCrcTest](../tests/ringbuffer/test_record.cpp) | Exact and shorter inputs, oversized field declarations, unaligned placement, field offsets, link changes and payload coverage support I2 and I5. |
| [RingBufferTest, RingBufferBoundaryTest and RingMetadataTest](../tests/ringbuffer/test_ringbuffer.cpp) | `PendingWriteWithIncompleteFinalPayload` checks a pending reservation, unchanged failed append, surviving first record, next counter 3 and two neighboring bytes. `TailWithOneByteTooLittleForHeader` tests a checksummed endpoint and a pending backup. Exact fill, wrap and independent link repair exercise I4–I7. |
| [CollectionTest, CollectionConfigTest, CollectionIteratorTest and CollectionRecoveryTest](../tests/ringbuffer/test_ringbuffers.cpp) | Invalid indices, descriptors, mismatched counts, malformed distances with matching inverses, independent rings and bounded CRC exhaustion. `FullSystemRingDeclinesDiagnosticWithoutEviction` observes `buffer_too_small`, unchanged bytes and a subsequent normal write. |
| [RingCrashTest and RingCrashBoundaryTest](../tests/ringbuffer/test_crash.cpp), [CollectionCrashTest and CollectionCopyTest](../tests/ringbuffer/test_ringbuffers_crash.cpp) | Locally reconstructed intermediate write and repair states exercise pending reservations, eviction, reformat, clock updates, recovery retries and saved cursors. Results include validated order, retained watermarks and unchanged healthy history in the checked cases. |
| [BatchTest](../tests/ringbuffer/test_recordbatch.cpp) | Byte and record limits, untouched destination suffixes, missing final bytes, retained links, structural errors and cursor progress support the packed path. |
| [SnapshotTest and SnapshotLifetimeTest](../tests/ringbuffer/test_ringsnapshot.cpp), [CollectorTest](../tests/daemon/test_collector.cpp) | Exact-size and short destinations, stale hints, wrap, damaged boundaries, source reuse, independent validation and a full retry. `InvalidPayloadRepairsAndRetriesDuringSamePass` observes live verification after a copied record fails. |

### Verification run

On Windows x86-64, CMake Debug targets `logweaver_tests`,
`logweaver_client_tests`, `logweaver_mutex_tests`, `logweaver_crash_tests`
and `logweaver_daemon_tests` were up to date. The selected CTest suites
passed **242/242** on rerun. The initial sandbox run passed 233 cases and
failed nine standalone named-mutex cases, including one timeout. Windows
denied access to the mutex marker. Rerunning the same selection with access
resolved all nine. Strict OpenSpec validation passed **21/21**.

```sh
ctest --test-dir build/Debug --timeout 90 --output-on-failure -R '^(Batch|Collection|Collector|Logger|NamedMutex|Record|Ring|Snapshot|Storage|TouchMemory)'
openspec validate --all --strict --no-interactive
```

## Confirmed implementation gaps

**IMPLEMENTATION GAP — none established for local byte extents or finite
recovery in the reviewed scope.** The caller checks in the matrix explain
why low-level functions such as `read_at`, `block`, `state_field` and
`invalidate` need no second independent size check for the paths reviewed.
Successful tests alone would not justify that conclusion. A plausible stale
state can pass a local check without proving the logical freshness of
unvisited records.

## Specification and documentation gaps

- **SPECIFICATION GAP — target limits.** The format and configuration
  documents describe byte widths and total size. The maximum supported
  mapping or independent span relative to `PTRDIFF_MAX` on narrower ABIs
  is unspecified. Clarify the target matrix before requiring a size policy.
- **CONDITIONAL — ownership and aliasing.** The storage guide requires
  separate output. The packed and physical acquisition helpers compare the
  destination to the selected ring. The caller supplies independent output
  for the entire operation, including other rings and collection metadata.
  Input fields stay stable through copying. `Storage` uses separate size
  and detail vectors, and the collector owns its copy array. Document these
  boundaries together for direct callers of the internal interfaces.
- **CONDITIONAL — position and iterator validity.** A physical position
  belongs to the current ring and generation of its live bytes. An external
  cursor is only a hint. The [reading contract](../openspec/specs/ring-reading/spec.md)
  allows internal iterator errors and exceptions. The public client returns
  statuses. These layers have different error interfaces.
- **SPECIFICATION GAP — scope of successful checks.** The
  [packed](../openspec/specs/record-batches/spec.md) and
  [snapshot](../openspec/specs/ring-snapshots/spec.md) contracts distinguish
  structural access from integrity checks. Clarify what callers may infer
  from a fast count or endpoint when only an earlier completed slot remains
  usable. Full validation already has a stricter two-slot rule. No change to
  publication or salvage policy is assumed here.

## Proposed Phase 3B functional unit tests

**TEST COVERAGE GAP.** Each case targets a combination or boundary beyond
the existing examples. Use local arrays or vectors, synthetic records and
predefined states. Compare before/after bytes where preservation is required.
These are proposals only. Status names below refer to the low-level ring
interfaces. A missing optional is identified explicitly.

| ID and initial configuration | Operation | Expected status | Result and required survivors | Guarantee |
| --- | --- | --- | --- | --- |
| B1. Zero-filled spans of 455 and 456 bytes, then 716 and 717 bytes with a valid one-ring size of 221 | Validate the first pair. Initialize the second pair with valid metadata and default routing | `buffer_too_small`, `configuration_lost`, `buffer_too_small`, `none` respectively | First three unchanged. Last forms an empty valid collection, no prior records | Fixed-edge threshold and minimum partition are distinct |
| B2. Two one-record rings with no slack and one record each. Both final descriptors describe one extra byte with consistent individual checksums. Keep the original config and identity | Select the second reader and attempt an indexed write to it | No reader, then `recovery_required` | No reservation or mutation. Preserve both frames and the trailing table | Independent upper extent check during selection, before taking the ring view |
| B3. C = 202, two complete empty-field records with counters 1 and 2. Earlier reservation unavailable, completed state reports three records with a matching checksum | Validate, append, then repair | `invalid_state`, `invalid_state`, `none` | No pre-repair mutation. Repair reports lost state, keeps both records in order and validates | Capacity bound on count independent of CRC or an available alternate slot |
| B4. Complete A, B and C with short text and binary fields. B has only part of its final binary field persisted, with old bytes in its remaining allocated space and a mismatched payload CRC. State and links are complete | Decode B, validate ring, repair and validate again | B decodes structurally, then `corrupted_record`, `none`, `none` | A and C retain original offsets, payloads and counters. B leaves a hole | Distinguish in-bounds partial data from a short source span |
| B5. Three equal complete frames A, B, C fill D. A fourth reservation is pending after wrap, A is retired and the replacement header at zero is incomplete | Attempt append, repair, then write one equal frame | `recovery_required`, `none`, `none` | B and C survive in place. No incomplete frame appears. The new frame uses counter 5 at zero and evicts neither survivor | Combine pending floor, physical wrap and partial eviction in one deterministic case |
| B6. Two rings with one intact payload each and a damaged mutable link in the second. Provide a one-element details span between untouched entries in a local result array | Collection repair with short details span, then validate | `none` for both | Summary covers two rings, one repaired. Only detail slot zero is filled. Both surrounding entries and first ring bytes stay unchanged. Both payloads survive | Output capacity is independent of the number of rings repaired |

## Recommended Phase 3C implementation work

1. Resolve the supported address-width and maximum-span question first.
   If a supported target permits differences outside `ptrdiff_t`, choose
   an explicit size contract or retain checked numeric offsets where needed.
   Keep any decision about changed behavior in the normal design workflow.
2. Use B1–B6 to check the identified boundaries before changing hot-path
   code. Preserve allocation-free normal insertion, local placement checks,
   constant-work snapshot selection and the permitted exhaustive retry.
   This review supplies no basis for an additional full walk on each write.
3. Review diagnostic delivery separately. A failed system insert can reach
   synchronous standard-error output while ownership is held. The observed
   fallback and no-eviction results establish only the local interaction.
   No delivery-policy change is proposed in this phase.

## Remaining uncertainties

- **UNRESOLVED.** Linux, macOS and narrower pointer models were not executed
  in this checkout. The source argument depends on the native mapping and
  pointer-difference conditions above.
- **UNRESOLVED.** No set of these examples establishes all combinations of
  interrupted state or proves the absence of out-of-range reads. Unchanged
  neighboring bytes only observe writes at the locations compared.
- **UNRESOLVED.** Progress of external diagnostic delivery and a guarantee
  for every public operation remain outside this local-memory conclusion.
  ADR 0002 stays Accepted. No ADR is awaiting acceptance.

## Phase 3B verification — 2026-12-30

This section records new evidence against the six proposals above. The
Phase 3A classifications describe the earlier review. The tests use local
arrays or vectors and the existing [layout helpers](../tests/ringbuffer/storage_fixture.hpp).
The production baseline is `8085648`. No production, format, API,
dependency or specification change was needed.

### Results by case

The **actual** column describes assertions observed in Windows Debug.
The last column reports separate executions of the same cases in Linux
x86-64 under WSL. All six focused coverage gaps are closed for the states
listed.

| Case and test source | Initial state and operation | Expected | Actual | ASan / UBSan |
| --- | --- | --- | --- | --- |
| B1 [CollectionConfigTest.FixedEdgesAndMinimumPartitionThresholds](../tests/ringbuffer/test_ringbuffers.cpp) | Validate zeroed 455- and 456-byte collections. Initialize 716 and 717 bytes with a 221-byte ring and default routing. | Reject the short fixed edges, missing configuration and short partition without writes. Accept the exact minimum. | `buffer_too_small`, `configuration_lost`, `buffer_too_small`, `none`. First three arrays unchanged. Last validates with one empty ring and counter zero. | Pass / Pass |
| B2 [CollectionConfigTest.FinalDescriptorExceedsPartitionByOneByte](../tests/ringbuffer/test_ringbuffers.cpp) | Two full rings, no slack. Both final descriptor lengths are one byte too large with matching descriptor CRCs. Keep original configuration and identity. Select reader 1 and append to ring 1. | No reader, `recovery_required`, no reservation or mutation. | Reader unavailable, append returned `recovery_required`, counter stayed at 2. Both rings retained original bytes and the entire prepared array including the trailing table stayed unchanged. | Pass / Pass |
| B3 [RingBufferBoundaryTest.CountExceedsDataCapacityWithoutBackup](../tests/ringbuffer/test_ringbuffer.cpp) | Two 101-byte frames fill the data area. Backup unavailable. Completed count and watermark both 3 so the watermark check alone would allow the count. Validate, append and repair. | Both initial operations return `invalid_state` without writes. Recover both frames from data. | Both statuses and byte comparisons matched. Repair returned `none` with `state_lost`, retained counters 1 and 2 at 0 and 101, preserved the data area and passed validation. | Pass / Pass |
| B4 [CollectionRecoveryTest.PartialBinaryFieldLeavesHoleBetweenSurvivors](../tests/ringbuffer/test_ringbuffers.cpp) | Three 106-byte frames. B's last two blob bytes retain old contents. Decode, check payload, validate and repair. | Framing succeeds, payload CRC fails. Validation reports `corrupted_record`. Keep A and C in place. | B decoded with the mixed field. Validation returned `corrupted_record`. Repair and revalidation returned `none`. Only A and C survived at 0 and 212 with their payloads, in orders 1,3 and 3,1. Links skip B's former interval. | Pass / Pass |
| B5 [CollectionRecoveryTest.InterruptedWrapAfterEvictionKeepsReservation](../tests/ringbuffer/test_ringbuffers.cpp) | A, B and C fill three 102-byte slots. Use the fourth append's reservations, restore the earlier committed state and bytes beyond the replacement header prefix, and leave A retired. Append, repair and retry. | Unchanged `recovery_required` state, then repair keeps B, C and floor 4. Next append uses offset 0 and counter 5. | First append returned `recovery_required` without mutation. Repair returned `none`. B and C remained at 102 and 204. Retry succeeded with no eviction. Forward and reverse orders were 2,3 and 3,2 before retry, then 2,3,5 and 5,3,2. Validation passed. | Pass / Pass |
| B6 [CollectionRecoveryTest.RepairDetailsLimitedToSuppliedSpan](../tests/ringbuffer/test_ringbuffers.cpp) | Two singleton rings. Only one half of ring 1's next link has changed. Supply the middle one of three initialized result objects to repair. | Account for both rings, repair one, write only ring 0's details and preserve both records. | Initial `corrupted_link`, then repair and validation returned `none`. Two recovered, one ring affected, no losses. Middle result reported one healthy survivor. Both adjacent results and ring 0 bytes stayed unchanged. Both records retained their counters and messages. | Pass / Pass |

### Other functional coverage

- Extended [RecordTest.ExactFit](../tests/ringbuffer/test_record.cpp) to
  compare all decoded fields and check that the final binary field ends at
  the exact end of the allocation. It passed in all three runs.
- [RingBufferTest.Empty, RingBufferBoundaryTest.MinimumSize and ExactFill](../tests/ringbuffer/test_ringbuffer.cpp)
  already cover empty state, singleton replacement and exact placement.
  The same file covers repeated recovery in `RepairIsIdempotent` and
  reservation preservation in `PendingWriteWithIncompleteFinalPayload`.
  [OnlyPendingReservationSurvivesRepeatedRepair](../tests/ringbuffer/test_crash.cpp)
  covers repeated repair with only the reservation left.
- [SnapshotTest.ExactSizeOrNoWritesEvenAcrossWrap](../tests/ringbuffer/test_ringsnapshot.cpp)
  already checks exact capacity, one byte short, other short lengths and the
  whole unchanged output on failure. `SnapshotLifetimeTest.DestroyedStorageBeforeValidationAndIteration`
  keeps the destination alive after the source goes out of scope, then
  validates and iterates in both directions. These cases passed unchanged.

### Compilation and execution

| Configuration | Compilation and runtime | CTest execution | Diagnostic messages and assertion failures |
| --- | --- | --- | --- |
| Windows x86-64, MinGW GCC 15.2, existing Conan Debug build | Built and linked successfully | 7/7 focused cases including the extended exact-fit case, then 344/344 across the full suite | No assertion failures. Ordinary Debug build |
| Windows MinGW sanitizer probes | Both probes reached the linker. It could not find `-lasan` or `-lubsan` | Neither instrumented configuration executed on Windows | Runtime libraries unavailable. No test result from these probes |
| WSL Linux x86-64, GCC 13.3, ASan | Built and linked with `libasan.so.8` | 173/173 local container tests | No ASan report or assertion failure |
| WSL Linux x86-64, GCC 13.3, UBSan | Built and linked with `libubsan.so.1` | 173/173 local container tests | No UBSan report or assertion failure |

Both WSL builds used CMake 3.28.3, Ninja and the installed GoogleTest
CMake package. The selection covers the same record, batch, ring,
collection and snapshot tests in each build, including the local
interrupted-operation fixtures. Instrumentation applied to the project
implementation and test translation units. These are separate build
directories with no changes to project defaults.

```sh
set -e
for check in address undefined; do
    out="build/phase3b-$check"
    cmake -S . -B "$out" -G Ninja -DCMAKE_BUILD_TYPE=Debug \
        -DBUILD_TESTING=ON -DLOGWEAVER_BUILD_DAEMON=OFF -DLOGWEAVER_BUILD_EXAMPLES=OFF \
        "-DCMAKE_CXX_FLAGS_DEBUG=-g -fsanitize=$check -fno-sanitize-recover=all -fno-omit-frame-pointer -fno-pie" \
        "-DCMAKE_EXE_LINKER_FLAGS_DEBUG=-fsanitize=$check -no-pie"
    cmake --build "$out" --target logweaver_tests logweaver_crash_tests --parallel 4
    ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
        ctest --test-dir "$out" -R '^(Batch|Collection|Record|Ring|Snapshot)' \
        --timeout 120 -j 2 --no-tests=error --output-on-failure
done
```

### Interpretation and Phase 3C

No observed result contradicted the Phase 3A expectations. The implementation
review explains the checks and finite progress. The unit tests establish
the statuses, preserved bytes and recovered order for these particular
states. The instrumented runs add evidence about executed memory accesses
and arithmetic on Linux x86-64 only. They cannot establish all combinations
of partial writes, all target widths or complete compliance with ADR 0002.

B1 and B2 concern specific collection thresholds and one descriptor.
B3–B5 each select one intermediate state. B6 checks a single short output
span. No new functional discrepancy justifies changing the hot path or
recovery algorithm. The public client's response to a damaged **record link**
still lacks the direct observation described in Phase 3A. The existing
client recovery test changes a configuration byte. macOS, narrower ABIs
and native Windows sanitizer runs remain unverified here.

Phase 3C should clarify supported address widths and `ptrdiff_t` limits,
the lifetime of borrowed views and the required independence of input,
output and live storage. It should also resolve how the
[recovery diagnostic requirement](../openspec/specs/storage-recovery/spec.md)
to fall back to standard error when SYSTEM insertion fails can be met
while preserving the caller's progress under [ADR 0002](adr/0002-client-failure-isolation.md).
No delivery-policy decision is made here.

## Phase 3C implementation and evidence

2026-12-30. This update resolves the earlier open items under
[ADR 0002](adr/0002-client-failure-isolation.md). See the
[requirement assessment](reliability-audit.md#phase-3c-assessment) for
conclusions and limits. All new scenarios use synthetic records and local
arrays or the project's isolated temporary storage and process fixtures.

### Size and representation

[ADR 0003](adr/0003-supported-memory-model.md) supports 32-bit and 64-bit
applications. [Binary primitives](../src/ringbuffer/binary.hpp) require
eight-bit bytes and the fixed-width integers. The [shared limit](../src/platform/storageextent.hpp)
is the minimum of UINT64_MAX, SIZE_MAX, PTRDIFF_MAX, INT64_MAX and any
narrower native file limit. A 32-bit signed difference gives 2 GiB minus
one byte. The pointer width alone cannot establish the bound.

- [Required size](../src/ringbuffer/ringbuffers.cpp) bounds the count by
  the space for two edges and minimum rings before computing offsets.
  Each additional ring must fit the remaining space before addition.
  The [configuration parser](../src/storage/config.cpp) and staging creator
  use that calculation. Native conversion of a decoded count follows the
  same footprint check. Slack counts when opening the actual file.
- [Windows](../src/platform/mappedfile_windows.cpp) and
  [POSIX](../src/platform/mappedfile_posix.cpp) check creation before file
  creation and inspect existing positive lengths before narrowing, mapping
  or recovery. An excessive observed length raises invalid_argument,
  translated to storage_error. A native inspection failure can instead
  yield platform_error. Neither path rewrites existing storage.
- [BasicIterator::offset](../src/ringbuffer/ringiterator.cpp) subtracts
  the ring data base from a decoded record start in the same array.
  Empty positions return the sentinel. The difference is smaller than
  the bounded extent. Physical distances, wrap and snapshot rebasing use
  checked offsets and remaining sizes. Packed runs track byte counts.
  Treat each independent range used for subtraction as a single live
  array no longer than PTRDIFF_MAX, including outputs and temporary views.
  The ordinary append has no new per-record check.
- V6 retains little-endian fixed-width fields, including 64-bit counters,
  offsets and distances. The same bytes need a representable extent on
  every participant. The [deployment rules](../src/storage/README.md#deployment)
  still require compatible native locks. Windows uses file identity,
  a named mutex and a LONG marker. Linux shares a native pthread layout.
  macOS uses a file lock and mapped marker. Mixed-width operation was
  not tested. A matching file format alone cannot establish it.

### Borrowing, copying and fast reads

Public C and C++ callers keep text, format and attachment ranges readable
and unchanged through return. Internal LogEntry fields must remain stable
through copying. A live reader requires the mapped ring and exclusion.
Use a physical position only in its original ring with placement and record
intact. Modifications invalidate its live iterators and borrowed records.
Keep the referenced bytes unchanged through the last field view. A count
or endpoint may use one completed slot. Only full validation checks the
required backup, complete chain and payload CRCs.

ReadCursor copies the counter and offset without retaining memory. The live
reader checks a matching hint or falls back to the counter. Snapshot acquisition
uses only hint geometry. It can read the authoritative tail header but never
decodes a record via the hint. After acquisition, captured metadata and the
unchanged destination suffice for snapshot validation and traversal.
RecordBatch borrows only the packed prefix and walks by serialized length.
Keep either array stable through iterators and records. See
`SnapshotLifetimeTest.DestroyedStorageBeforeValidationAndIteration` and
`BatchTest.PackedBytesSurviveSourceReuseAndRetainPhysicalLinks`.

The caller supplies writable snapshot and batch destinations disjoint from
the entire collection, even when the inexpensive overlap test sees only one
ring. Repair detail output is independent of storage and fallback inputs.
The caller retains ownership. Separate vectors for partition sizes, repair
results and the collector's copy, stack encoding arrays and disjoint replica
slots establish non-overlap for internal byte copies. Preserve the existing
checks against overlapping source records, the selected ring and repair
output. No extra payload copy or ownership mechanism is needed.

### Diagnostic delivery and functional outcomes

[Storage](../src/storage/storage.cpp) returns the local insertion result.
It tolerates missing per-ring detail allocation and contains formatting
and process lookup exceptions. A failed repair still throws and leaves the
marker pending. The client has no external sink. The
[daemon](../src/daemon/diagnostics.hpp) owns recovery failure output and
fallback for missed local reports. No lock, retry, signal or worker change
was required. See [ADR 0004](adr/0004-local-client-diagnostics.md).

| Case | Observed outcome |
| --- | --- |
| Capacity | `CompleteWindowFitsNativeAndNarrowerLimits`, `NativeLimitIncludesBothCollectionEdges` and `RejectOversizedCreationBeforeOpeningFile` passed. Numeric totals include both edges. Exact fit succeeds, one more byte fails and oversized creation leaves no file. |
| C1 [Storage](../tests/storage/test_storage.cpp) | `RecoveryReportsLinkRepairOnceAndKeepsRecords` passed. One repair preserved three payloads. SYSTEM 4 reports the link, three available and recovered, zero discarded, unchanged floor 3 and ring 1 details. |
| C2 | `TinySystemRingDropsReportSilentlyWithoutAnotherRepair` passed. One repair across two verifications, empty streams, no SYSTEM record, survivor 1 and ordinary append 2. |
| C3 | `FullSystemRingKeepsAllBytesUntilOrdinaryEviction` passed. The complete ring and order stayed unchanged at counter 2. Ordinary append 3 evicted just the oldest record. |
| C4 | `LostIdentityBlocksAllAccessUntilRepaired` passed. Two attempts for two calls, no output, metadata_lost and unchanged damaged bytes. Reacquisition remained possible and restoration of one identity copy allowed recovery. |
| C5 | `MissingMetadataLeavesOriginalFailureAndBytesIntact` and `MissingRepairDetailAllocationPreservesSuccessfulWrite` passed. Missing metadata declined reporting silently. The existing static-client allocation fixture exhausted optional details, leaving successful repair, local summary and subsequent write. |
| C6 [Daemon](../tests/daemon/test_collector.cpp) | `DaemonReportsUnavailableRecoveryAndSuppressesRepeatedFailures` and `FullSystemRingCannotLoseRecordsToCollisionReports` passed. Standard error retained the unavailable report, one repeated-failure notice and collision fallback. Collection retained the original events. |
| [Public link retry](../tests/client/test_logger.cpp) | `InterruptedTailLinkDefersRepairToNextPublicWrite` passed. Only the tail next-link complement was changed. The first append returned storage_error and left all data bytes unchanged. A raw guard observed the pending marker and passed it on. The next public write repaired, kept 1–3, recorded SYSTEM 4 and appended 5. Validation succeeded with no external output. The earlier configuration-byte test still passes separately. |

### Verification scope

- Windows x86-64 MinGW 15.2 Debug passed 353/353, including the daemon.
  Normal shared Release used -O3 and NDEBUG. The build rules and DLL imports
  contained no sanitizer options or libraries. Both C entry points remain exported.
- Windows MSVC 19.51 x86 Release passed 276/276 with the daemon disabled.
  The executable was verified as PE i386. The old 2 GiB configuration
  assumption was replaced by a portable unit example and explicit native
  boundary cases. No multi-gigabyte arrays or oversized real files were used.
- Linux x86-64 WSL GCC 13.3 passed 232/232 separately under ASan and UBSan.
  Both sets contained all 173 prior cases, one new container limit case
  and 58 client, storage, configuration and input preparation cases.
  The first ASan run exposed a mismatch between GoogleTest's nothrow
  allocation and the static client test's replacement delete. Pairing
  the test replacements fixed it without disabling runtime checks.
  A clean UBSan rebuild included the final metadata case. Both final test
  lists matched and reported no runtime diagnostics.

The executions support the reviewed bounds and finite progress arguments.
They do not cover all possible interrupted states, real large-file limits,
mixed-width sharing, Linux 32-bit, ARM64, macOS or native Windows sanitizers.
The operating system must still provide stable memory and working exclusion.

## Phase 3D follow-up

The daemon now carries copied recovery text or numeric fields across
unlock. A blocked test destination allowed a second participant to acquire
the same storage and write before delivery completed. See
[ADR 0005](adr/0005-standalone-daemon-diagnostic-delivery.md) and
[storage recovery](../openspec/specs/storage-recovery/spec.md).
This change leaves the reviewed local buffer algorithms unchanged.
