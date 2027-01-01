# Ring storage Specification

## Purpose

Define v8 partitioning, relative links and read-only validation for a bounded collection in caller-supplied memory. Publication and repair have separate contracts.

## Requirements

### Requirement: Partition layout

The collection SHALL store little-endian copies at opposite ends, each containing configuration, global counter, identity/clock metadata and descriptors in order from the edge inward. One 44-byte offset schedule precedes the leading descriptors only. Descriptors use absolute storage offsets and ring sizes including headers. Rings are contiguous in index order after the leading table. Slack precedes the trailing table.

#### Scenario: Slack after the final ring

- **WHEN** the supplied span exceeds the required size by 20 bytes
- **THEN** the final ring keeps its configured size and the trailing metadata remains at the far edge

#### Scenario: Minimum capacity

- **WHEN** a ring has 223 bytes
- **THEN** two 60-byte states leave room for one empty 103-byte record

### Requirement: Explicit formatting

Initialization SHALL reject empty or oversized partitions, insufficient memory, overlapping size inputs, a zero UUID, zero timer frequency and any of eight routes outside the partition before reformatting. Reformatting retires both old identities and invalidates old signatures in the new ring data areas before publication.

#### Scenario: Interrupted reformat

- **WHEN** formatting stops after both old identities were retired but before a new identity was published
- **THEN** repair cannot attach the old history to a new UUID

#### Scenario: Rejected layout

- **WHEN** a proposed ring is too small or the final route equals the ring count
- **THEN** initialization rejects the layout before reformatting existing bytes

#### Scenario: Relocation

- **WHEN** an intact collection is copied to another address and reopened
- **THEN** the same partition, routing, identity and records are readable

### Requirement: Independent metadata protection

Full validation SHALL check v8 signatures, CRCs and consistency of both copies. Each descriptor has a CRC and the table checksum covers the ordered offset/size pairs. Identity metadata binds the UUID and clock to the configuration generation and fingerprint. The two global counter replicas must agree and their generations equal the counter.

#### Scenario: Overlapping descriptor

- **WHEN** a descriptor with a recomputed checksum intrudes into the previous ring
- **THEN** full validation rejects the partition

#### Scenario: Damaged second copy

- **WHEN** one table or global counter copy differs from the valid first copy
- **THEN** the collection fails full validation even if some records remain readable

### Requirement: Ring state and physical geometry

Each ring SHALL have CRC-protected states at opposite ends around its data area. The completed even generation follows the odd reservation generation with the same watermark. Empty state uses count zero and invalid endpoints. Otherwise first and last are absolute data offsets. Count cannot exceed the number of minimum frames that fit.

#### Scenario: Unfinished publication

- **WHEN** the newest valid state is an odd generation
- **THEN** validation reports recovery_required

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

### Requirement: Complete read-only validation

Full validation SHALL check each live record CRC, extent, reciprocal links, endpoints, count and strictly increasing positive counters bounded by the ring watermark. The global watermark must cover all ring watermarks. Normal validation SHALL take O(rings + live record bytes), with one complete record walk per healthy ring, no allocation, mutation, merging or cross-ring uniqueness check.

#### Scenario: Repeated local identity

- **WHEN** two consecutive records have equal counters and valid CRCs
- **THEN** that ring fails validation

#### Scenario: Independent sequences

- **WHEN** different rings each contain counter 7 and all local and global invariants hold
- **THEN** collection validation succeeds

#### Scenario: Recovered tail

- **WHEN** the last record has counter 10 and the ring watermark is 13
- **THEN** a global watermark of 13 is sufficient but 12 fails validation

### Requirement: Representable local windows

The whole contiguous collection SHALL fit the least of the v8, size_t, ptrdiff_t and platform file limits, including INT64_MAX. Calculation SHALL include both sets of headers and descriptors, the schedule and every ring. Independent byte windows used for differences MUST fit ptrdiff_t within one array. Callers MUST keep borrowed inputs stable and working storage separate from preserved bytes and meet copy primitive overlap rules.

#### Scenario: Exact 32-bit difference bound

- **WHEN** two legal rings and collection overhead total 2147483647 bytes on a conventional 32-bit target
- **THEN** the size calculation accepts the total and rejects one additional byte without allocating either window

### Requirement: Optional offset schedule

Three contiguous half-open UTC nanosecond intervals SHALL share four boundaries, three signed minute offsets, a 16-bit count and independent CRC. Use the existing mutex. Structural or CRC failure SHALL affect only offset availability.

#### Scenario: Interrupted maintenance

- **WHEN** an update leaves invalid optional metadata
- **THEN** validation and recovery of valid events still succeed
