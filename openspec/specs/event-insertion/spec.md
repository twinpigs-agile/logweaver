# Event insertion Specification

## Purpose

Define placement, bounded history and counter publication under exclusive access to [ring storage](../ring-storage/spec.md).

## Requirements

### Requirement: Independent routing

Routed writes SHALL select the persisted severity route. Ordinary routed writes reject system severity. Internal system writes set code 7 explicitly. INFO remains the entry default. Routing indexes the mapping directly by code. Indexed writes bypass routing while retaining a valid supplied level. Only the selected history may change.

#### Scenario: Shared route

- **WHEN** fatal and critical map to the same index
- **THEN** both appear there in counter order and retain their distinct severities

#### Scenario: Bad index

- **WHEN** an indexed write names a nonexistent ring
- **THEN** the write reports invalid_index without reserving a counter

### Requirement: Whole-record placement and eviction

An append SHALL start at zero in an empty ring, otherwise immediately after the tail if it fits before the physical end, or at zero on wrap. It SHALL retire the oldest prefix necessary to make room and keep a single chronological turn. Interior holes need not be filled. Success reports the new offset, counter and number evicted. Placement checks and relinking require O(1 + evictions) link work in addition to processing the new bytes, without heap allocation.

#### Scenario: Exact fill

- **WHEN** the next complete record exactly fits the remaining nonconflicting tail space
- **THEN** it is appended without wrapping or evicting a neighbor

#### Scenario: Complete replacement

- **WHEN** a full-capacity record arrives in a nonempty ring
- **THEN** all previous records in that ring are evicted and the new record is a singleton at zero

#### Scenario: Protected history

- **WHEN** an internal write disallows eviction and placement would evict a record
- **THEN** it fails with buffer_too_small and leaves the history intact

### Requirement: Preflight before reservation

A normal append SHALL reject invalid entries, overlap with the target ring, oversized records, pending state, inconsistent required placement links and exhausted counters or generations before reserving the event. The writer checks placement dependencies without scanning unrelated histories.

#### Scenario: Oversize

- **WHEN** an encoded record exceeds the selected data capacity by one byte
- **THEN** record_too_large is returned without changing the counter or history

#### Scenario: Broken closing link

- **WHEN** the tail points past the head instead of closing the ring
- **THEN** the append fails before evicting records

#### Scenario: Counter exhausted

- **WHEN** the shared watermark is the largest unsigned 64-bit integer
- **THEN** the next write fails with counter_overflow instead of wrapping

### Requirement: Global reservation and publication

Collection writes SHALL reserve the next counter above the shared watermark, initially zero. Both global replicas reserve the next value before local publication. A pending local reservation precedes invalidation, record insertion and relinking. Completed state publishes the resulting chain. [Recovery](../storage-recovery/spec.md) may preserve a reservation without a surviving record.

#### Scenario: Interleaving

- **WHEN** the first three writes select rings A, B, A
- **THEN** A contains counters 1 and 3 and B contains 2

#### Scenario: Interrupted reservation

- **WHEN** a process dies after the counter is reserved but before a complete event survives
- **THEN** a retained reservation is never assigned to a later event

### Requirement: Source offset framing

Insertion SHALL preserve the source minutes in the CRC-covered header for values -1439 through 1439 or -32768. Reject other codes during structural decoding.

#### Scenario: Known UTC

- **WHEN** the source offset is zero
- **THEN** the reader distinguishes it from unavailable metadata
