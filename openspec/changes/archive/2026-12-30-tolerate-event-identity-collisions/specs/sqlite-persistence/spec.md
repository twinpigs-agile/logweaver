## MODIFIED Requirements

### Requirement: Atomic publication

A nonempty snapshot SHALL commit all new events and the corresponding per-UUID, per-ring checkpoint at the greatest processed counter with its authoritative original CRC, including duplicate or discarded tails in one transaction. Prepared statements consume borrowed records directly. A failed transaction rolls back. Empty input does nothing.

#### Scenario: Successful publication

- **WHEN** a validated suffix ends at counter 12 with CRC 100
- **THEN** its events and checkpoint (12, 100) become visible together

#### Scenario: Checkpoint failure

- **WHEN** a database constraint prevents publication after several inserts
- **THEN** none of the inserts or checkpoint changes from that transaction become visible

### Requirement: Retry and durable floor

The event key SHALL be (storage_id, counter) independent of event time and ring. New events insert directly. A conflicting key with matching original CRC is idempotent. Incoming conflicts are discarded. Unrelated failures MUST propagate. A retry SHALL neither regress a checkpoint nor reinsert a missing row at or below that ring's checkpoint. The durable floor is the largest surviving counter or checkpoint for the UUID, or zero when neither exists.

#### Scenario: Overlapping retry

- **WHEN** records 5 and 9 were committed and expired, and a retry contains 5, 9, 11
- **THEN** only 11 is inserted and the checkpoint advances to 11

#### Scenario: Counter gap across rings

- **WHEN** ring A committed 12 and ring B has unread 8
- **THEN** A does not suppress B’s event

#### Scenario: Identity conflict

- **WHEN** the same UUID and counter arrive with different time and CRC
- **THEN** the persisted event and its original ring remain unchanged and processing continues

#### Scenario: All events removed

- **WHEN** only a checkpoint remains and a retry changes its CRC
- **THEN** the checkpoint still detects the collision and sets the counter floor

## ADDED Requirements

### Requirement: Authoritative collision outcomes

SQLite SHALL honor a surviving event or available exact checkpoint CRC from any ring, including evidence supplied by the current collector after expiration. Matching input is silent. Differing input contributes to a committed collision summary. While such evidence exists neither input changes or recreates the event. Contradictory durable evidence, malformed keys or CRCs and disappearance of a conflicting row within a transaction SHALL remain errors.

#### Scenario: Mixed batch

- **WHEN** only 102 and 104 conflict in a snapshot from 101 through 105
- **THEN** 101, 103, 105 and checkpoint 105 commit together with two collisions reported

#### Scenario: Only collisions or duplicates

- **WHEN** all incoming keys already belong to another ring
- **THEN** the receiving checkpoint can advance using the persisted tail CRC even if only the original checkpoint remains for the tail

#### Scenario: Rollback after collision

- **WHEN** checkpoint publication fails after a collision and valid insertions
- **THEN** neither the insertions nor checkpoint changes are committed

#### Scenario: Malformed evidence

- **WHEN** a durable CRC is outside its representable range
- **THEN** the operation fails without treating it as an incoming collision
