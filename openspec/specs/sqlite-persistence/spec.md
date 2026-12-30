# SQLite persistence Specification

## Purpose

Persist [validated snapshots](../ring-snapshots/spec.md) in one local logweaver.db. The contract covers the current schema without migration from earlier layouts.

## Requirements

### Requirement: Durable event representation

SQLite SHALL create the directory and schema on demand, require WAL with FULL synchronization, and use a 100 ms busy timeout. A separate reader may retain its prior view while a writer commits.

#### Scenario: Concurrent reader

- **WHEN** another connection holds a read transaction during insertion
- **THEN** it sees its old view until refreshed and the new view contains both events and checkpoint

#### Scenario: WAL unavailable

- **WHEN** the opened database cannot enter WAL mode
- **THEN** opening fails as a database error

### Requirement: Logical fields

Each event SHALL store storage_id as 16 bytes (high half first, both big-endian), counter, original record_crc, ring, received_ns, time_base, monotonic_ns, indexed utc_ns, hostname, process, pid, tid, severity, tag, message, format and blob. Numeric values are signed 64-bit integers. Text retains explicit byte lengths and blobs retain binary bytes. Event UTC is time base plus monotonic nanoseconds. Reception UTC is sampled once per stored snapshot.

#### Scenario: Time disorder

- **WHEN** one snapshot spans midnight and contains a late event
- **THEN** all events enter the same table with their individual calculated UTC and one reception timestamp

#### Scenario: Binary round trip

- **WHEN** a tag contains embedded zeros and an attachment contains arbitrary bytes
- **THEN** reopening preserves those fields and the original CRC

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

### Requirement: Numeric failures

An unrepresentable counter or ring index SHALL fail the operation. An unrepresentable PID, TID, time component or calculated timestamp instead produces a system replacement tagged `logweaverd` in the same transaction, reporting offending values and reason. It retains identity, original CRC, representable origin metadata, format and attachment, zeroes invalid components and substitutes reception time for invalid UTC. These diagnostics stay in SQLite.

#### Scenario: Valid maximum

- **WHEN** the counter and UTC each equal INT64_MAX
- **THEN** both remain exact integers

#### Scenario: Invalid time sum

- **WHEN** two representable components add to more than INT64_MAX
- **THEN** the replacement uses received_ns for UTC, retains both components and later events still store

#### Scenario: Invalid process ID

- **WHEN** only PID is too large
- **THEN** the replacement retains event UTC and records zero PID with the original value in the diagnostic

#### Scenario: Invalid key

- **WHEN** the snapshot tail exceeds the signed counter range
- **THEN** the call fails without committing events or checkpoint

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
