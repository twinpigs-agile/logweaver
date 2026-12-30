# Ring reading Specification

## Purpose

Read one live ring under caller-provided exclusion. The reader holds no consumer state and offers no merged order across rings.

## Requirements

### Requirement: Borrowed directional ranges

A reader SHALL expose finite common bidirectional ranges, oldest first by default and newest first natively. Each step takes O(1) link transitions without allocation, payload copying or locking. Iterators identify both the ring memory and the current position. They return borrowed records by value. Modification or repair of that ring invalidates its iterators and records. Relocation or reinitialization invalidates all views.

#### Scenario: Wrapped history

- **WHEN** the chain visits A, B and C with a hole and a wrap before closing
- **THEN** forward iteration visits A B C once, native reverse visits C B A once and decrementing their ends selects C and A respectively

#### Scenario: Independent copies

- **WHEN** two iterator copies point at A and one advances
- **THEN** the other still points at A and a previously returned message remains readable while storage is stable

#### Scenario: Empty or distinct rings

- **WHEN** two empty rings occupy different spans
- **THEN** each begin equals its own end and the two ends compare unequal

### Requirement: Bounded structural navigation

Native traversal SHALL check visited extents, link complements, bounded distances, reciprocal transitions, endpoint/count constraints and counter order. It SHALL stop at its own end on detected corruption and retain the error. Dereferencing or stepping a failed iterator throws its ring error, including through adaptors with an unreachable interior bound. Navigation SHALL NOT verify payload CRC, repair data or require a complete validation pass.

#### Scenario: Bad reciprocal distance

- **WHEN** the next record points back by a different distance
- **THEN** the traversing iterator stops with corrupted_link instead of following another turn

#### Scenario: Payload-only damage

- **WHEN** a message byte changes without affecting framing
- **THEN** navigation still reaches the record and explicit CRC verification fails

#### Scenario: Pending reservation

- **WHEN** a native range opens on pending state
- **THEN** begin is at end with recovery_required

### Requirement: Position and counter search

Direct next and previous positions SHALL follow the physical circular links. Tail indexing counts backwards from zero and fails beyond the surviving count. The strict after range SHALL return surviving records with higher counters in increasing order, searching from the tail for a recent nonzero boundary. A failed boundary search exposes an empty range with the error on its initial iterator.

#### Scenario: Circular versus linear

- **WHEN** a singleton is queried for its physical successor and then iterated
- **THEN** its successor is itself but the public range contains just one record

#### Scenario: Gap

- **WHEN** counters are 1, 4, 8 and 12 and the boundary is 5
- **THEN** the first match is 8 and reversing the suffix yields 12 then 8

#### Scenario: Past tail

- **WHEN** the saved counter equals or exceeds the newest retained counter
- **THEN** the healthy suffix is empty

### Requirement: Independent resumption

A consumer SHALL maintain its own cursor per storage UUID and ring. Its counter is exclusive and its absolute offset is optional. A live offset matching the counter permits O(1) resumption after a reciprocal successor check when present. A stale or unavailable position SHALL fall back to the counter. The unread count counts surviving records, may require a walk and returns no value on a detected search failure. Counter gaps cannot quantify losses.

#### Scenario: Cursor coordinates

- **WHEN** the iterator points at the first byte of the data area
- **THEN** its cursor carries offset zero and the current counter, distinct from an unavailable offset

#### Scenario: Offset reused

- **WHEN** a new record occupies a saved offset with another counter and all survivors are newer
- **THEN** resumption includes the oldest survivor

#### Scenario: Lost position after repair

- **WHEN** the saved record was removed while its neighbors survived
- **THEN** resumption skips older survivors and returns those above the committed counter

#### Scenario: Two consumers

- **WHEN** one saved counter is 4 and the other is 9 for survivors 4, 8, 12
- **THEN** their unread counts are two and one independently

### Requirement: Live positions and copied cursors

Readers SHALL borrow live ring storage under the existing synchronization contract. A physical position, iterator, record and its fields require the corresponding ring and unchanged relevant bytes. A cursor SHALL contain only copied values, retaining no storage reference. Consumers MUST keep cursors scoped to the original identity and ring.

#### Scenario: Access ends

- **WHEN** a reader releases ownership and the ring changes before reacquisition
- **THEN** the consumer obtains fresh positions and can resume using copied cursor values under the existing stale hint rules

### Requirement: Scope of fast reads

Counts and endpoints SHALL describe the selected usable completed state only. Success SHALL NOT imply that both state slots agree, that all links are valid or that payload integrity has been checked.

#### Scenario: Missing backup state

- **WHEN** the completed state remains usable but its required backup is missing
- **THEN** a count can still be read and full validation reports invalid state
