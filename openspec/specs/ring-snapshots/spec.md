# Ring snapshots Specification

## Purpose

Separate a short, synchronized physical copy from independent verification and consumption. Unlike [packed batches](../record-batches/spec.md), the copy preserves distances.

## Requirements

### Requirement: Constant-work boundary selection

With writes excluded, acquisition SHALL determine the interval in O(1) from ring state, the committed cursor and, when needed, the tail header. It SHALL NOT parse the hint as a record, traverse the chain or verify payload CRCs. An empty ring or a committed counter at least as large as the watermark needs no copy. A destination overlapping the ring, invalid state, pending recovery or a required but impossible tail extent prevents acquisition.

#### Scenario: No unread data proven

- **WHEN** the committed counter reaches the ring watermark
- **THEN** zero bytes are copied and validation yields the original cursor

#### Scenario: Untrusted position

- **WHEN** a stale but geometrically plausible hint lands inside a newer payload
- **THEN** no header at that hint is trusted and validation starts at the known tail

#### Scenario: Invalid tail

- **WHEN** the tail declares an extent beyond the physical data area
- **THEN** acquisition reports corrupted_record without changing the destination

### Requirement: Inclusive physical interval

For a nonzero counter a geometrically usable hint SHALL select the start of the copy inclusively. Otherwise the copy starts at the actual first record. An invalid offset requests full coverage. The interval ends just after the last record and includes every hole and wrap byte. Acquisition SHALL use one or two transfers with no allocation. Insufficient space reports buffer_too_small and the exact interval length without any destination write.

#### Scenario: Unsuitable starting position

- **WHEN** a hint lies outside the live interval or leaves less than one header before the physical end
- **THEN** acquisition starts at the actual head if copying is needed

#### Scenario: Exact fit across wrap

- **WHEN** the chosen interval crosses the end with 120 bytes before wrap and 200 after, including padding
- **THEN** a 320-byte destination receives both spans unchanged

#### Scenario: Short by one

- **WHEN** the same interval has only 319 destination bytes
- **THEN** the required size is 320 and the entire destination stays unchanged

#### Scenario: Force full coverage

- **WHEN** the consumer keeps the committed counter and supplies invalid_offset while data may remain
- **THEN** the full live interval is acquired including already consumed records

### Requirement: Backward completeness proof

After unlocking, validation SHALL walk backwards from the captured tail, bounded by the stored count and geometry. It checks framing, physical bounds, payload CRC, complemented distances, closing geometry, reciprocal steps and strictly decreasing positive counters within the watermark. It must verify the first encountered record at or below the committed counter or reach the true first record. Earlier history beyond a proven boundary need not be validated.

#### Scenario: Covered checkpoint

- **WHEN** the copied counters are 4, 8, 12 and the committed counter is 5
- **THEN** the proof includes record 4 but exposes only 8 and 12

#### Scenario: Evicted checkpoint

- **WHEN** the oldest surviving counter is 10 and the committed counter is 5
- **THEN** reaching the actual first record proves that all surviving records are unread

#### Scenario: Damaged boundary

- **WHEN** the first record at the committed counter has a bad payload CRC
- **THEN** validation reports corrupted_record and exposes no prefix

### Requirement: Coverage versus corruption

A plausible predecessor needed outside a partial copy SHALL produce full_snapshot_required. An impossible step within the captured ring geometry or a mismatched reciprocal link SHALL produce corruption. A full copy SHALL never request another full copy.

#### Scenario: Stale hint too recent

- **WHEN** every copied record is newer than the checkpoint and a plausible predecessor lies before the copy
- **THEN** the consumer can retry once with the same counter and invalid offset

#### Scenario: Broken predecessor

- **WHEN** the previous distance reaches before the actual head
- **THEN** validation reports corrupted_link even on a partial copy

### Requirement: Publication and lifetime

Snapshots SHALL borrow only the copy and own their metadata. Until successful validation, on failure or with no unread records they expose an empty range and the input cursor. Otherwise they SHALL publish the validated tail counter and original absolute offset and expose only unread records through finite bidirectional ranges. Validation is linear in checked bytes. Each step takes O(1) link transitions. Neither allocates. Keep copied bytes stable through all views.

#### Scenario: Original mapping destroyed

- **WHEN** storage is destroyed immediately after a successful copy
- **THEN** validation and both iteration directions still work on the retained copy

#### Scenario: Lost newest record

- **WHEN** the watermark is 20 but repair left a surviving tail of 17
- **THEN** a consumer at 12 advances to 17 and a consumer already at 17 retains its exact input cursor

### Requirement: Independent snapshot destination

Callers SHALL provide a writable array independent of the complete source storage, including metadata and other rings. Once acquired, validation, iterators and field views SHALL depend only on captured values and the live unchanged destination. Acquisition SHALL treat the cached offset solely as a geometric hint.

#### Scenario: Original storage released

- **WHEN** the source ring and mapping are destroyed after acquisition of a valid full snapshot
- **THEN** the consumer can validate and iterate it while keeping the destination unchanged
