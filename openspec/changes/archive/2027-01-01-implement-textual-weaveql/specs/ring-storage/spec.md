## MODIFIED Requirements

### Requirement: Partition layout

The collection SHALL store little-endian copies at opposite ends, each containing configuration, global counter, identity/clock metadata and descriptors in order from the edge inward. One 44-byte offset schedule precedes the leading descriptors only. Descriptors use absolute storage offsets and ring sizes including headers. Rings are contiguous in index order after the leading table. Slack precedes the trailing table.

#### Scenario: Slack after the final ring

- **WHEN** the supplied span exceeds the required size by 20 bytes
- **THEN** the final ring keeps its configured size and the trailing metadata remains at the far edge

#### Scenario: Minimum capacity

- **WHEN** a ring has 223 bytes
- **THEN** two 60-byte states leave room for one empty 103-byte record

### Requirement: Independent metadata protection

Full validation SHALL check v8 signatures, CRCs and consistency of both copies. Each descriptor has a CRC and the table checksum covers the ordered offset/size pairs. Identity metadata binds the UUID and clock to the configuration generation and fingerprint. The two global counter replicas must agree and their generations equal the counter.

#### Scenario: Overlapping descriptor

- **WHEN** a descriptor with a recomputed checksum intrudes into the previous ring
- **THEN** full validation rejects the partition

#### Scenario: Damaged second copy

- **WHEN** one table or global counter copy differs from the valid first copy
- **THEN** the collection fails full validation even if some records remain readable

### Requirement: Relative circular links

Each record SHALL fit contiguously without crossing the physical end. In a singleton both links are zero. With multiple records the forward distances form exactly one turn, including holes, wrap padding and the closing distance. Each successor stores that same distance backwards.

#### Scenario: Wrap with a gap

- **WHEN** a start at 900 in a 1024-byte area is followed by a start at zero
- **THEN** the outgoing and reciprocal distances both equal 124 even if the first record occupies only 103 bytes

#### Scenario: Single record

- **WHEN** the first event is published
- **THEN** first and last coincide and the two complemented distances encode zero

#### Scenario: Short cycle

- **WHEN** the links close before the declared count or an interior step overlaps its predecessor
- **THEN** validation fails even if all payload CRCs match

### Requirement: Representable local windows

The whole contiguous collection SHALL fit the least of the v8, size_t, ptrdiff_t and platform file limits, including INT64_MAX. Calculation SHALL include both sets of headers and descriptors, the schedule and every ring. Independent byte windows used for differences MUST fit ptrdiff_t within one array. Callers MUST keep borrowed inputs stable and working storage separate from preserved bytes and meet copy primitive overlap rules.

#### Scenario: Exact 32-bit difference bound

- **WHEN** two legal rings and collection overhead total 2147483647 bytes on a conventional 32-bit target
- **THEN** the size calculation accepts the total and rejects one additional byte without allocating either window

## ADDED Requirements

### Requirement: Optional offset schedule

Three contiguous half-open UTC nanosecond intervals SHALL share four boundaries, three signed minute offsets, a 16-bit count and independent CRC. Use the existing mutex. Structural or CRC failure SHALL affect only offset availability.

#### Scenario: Interrupted maintenance

- **WHEN** an update leaves invalid optional metadata
- **THEN** validation and recovery of valid events still succeed
