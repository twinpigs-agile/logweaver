# SQLite persistence Specification

## Purpose

Persist [validated snapshots](../ring-snapshots/spec.md) in one local logweaver.db. Support database-local ingestion order and a focused upgrade from the preceding unversioned layout.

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

Each event SHALL store storage_id as 16 bytes (high half first, both big-endian), counter, original record_crc, ring, received_ns, time_base, monotonic_ns, indexed utc_ns, hostname, process, pid, tid, severity, tag, message, format and blob. Indexed batch_id lies outside the source record, CRC and identity. Numeric values are signed 64-bit integers. Preserve explicit text byte lengths and binary blobs. Event UTC equals time_base + monotonic_ns. Sample reception UTC once per snapshot.

#### Scenario: Time disorder

- **WHEN** one snapshot spans midnight and contains a late event
- **THEN** all events enter the same table with their individual calculated UTC and one reception timestamp

#### Scenario: Binary round trip

- **WHEN** a tag contains embedded zeros and an attachment contains arbitrary bytes
- **THEN** reopening preserves those fields and the original CRC

### Requirement: Atomic publication

A nonempty snapshot SHALL commit all new events and the corresponding per-UUID, per-ring checkpoint at the greatest processed counter with its authoritative original CRC, including duplicate or discarded tails in one transaction. Publish the batch assignment and watermark in that same transaction. Prepared statements consume borrowed records directly. A failed transaction rolls back. Empty input does nothing.

#### Scenario: Successful publication

- **WHEN** a validated suffix ends at counter 12 with CRC 100
- **THEN** its events and checkpoint (12, 100) become visible together

#### Scenario: Checkpoint failure

- **WHEN** a database constraint prevents publication after several inserts
- **THEN** none of the inserts, watermark or checkpoint changes from that transaction become visible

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

### Requirement: Persistent ingestion order

The internal database API SHALL read last_batch_id from a persistent singleton independent of source counters and surviving rows. Each inserting transaction SHALL assign the next positive signed 64-bit batch_id to all new rows, including replacements. The writer SHALL determine the candidate once under BEGIN IMMEDIATE and advance state exactly once if any row was inserted. Metadata statement count SHALL be constant per transaction. Other calls SHALL preserve the watermark.

#### Scenario: First and subsequent groups

- **WHEN** a new database receives multiple records together and another snapshot later
- **THEN** the initial watermark is zero, the first group shares 1 and the next insertion receives 2

#### Scenario: No new rows

- **WHEN** a snapshot is empty, already committed or consists entirely of discarded collisions or exact checkpoint evidence
- **THEN** checkpoint progress remains possible without consuming a batch identifier

#### Scenario: Mixed retry

- **WHEN** existing and new identities arrive together with a new replacement diagnostic
- **THEN** only the new rows share the next identifier and prior assignments and authoritative CRCs remain intact

#### Scenario: Writer coordination

- **WHEN** two connections take turns committing insertions to one database
- **THEN** they observe the same watermark and assign strictly increasing identifiers in commit order

#### Scenario: Exhaustion

- **WHEN** the watermark reaches INT64_MAX
- **THEN** inserting another new row fails with a database error and no committed changes while retries requiring no new row can succeed

#### Scenario: Indexed interval

- **WHEN** a reader selects batch_id greater than a lower bound and at most an upper bound
- **THEN** a non-unique events_batch_id index supports retrieving exactly the surviving rows in that interval regardless of timestamps

### Requirement: Focused schema upgrade

SQLite SHALL atomically initialize an empty database or upgrade the prior unversioned schema to user_version 1. Keep STRICT and WITHOUT ROWID events, existing keys, columns, timestamp index and checkpoints. Add a non-null INTEGER batch_id, preserve historical rows as zero and initialize database_state.last_batch_id to zero. Reject new unnumbered inserts. Reopen SHALL preserve state or fail with a database error for unsupported or inconsistent layouts.

#### Scenario: Previous database

- **WHEN** a previous database containing events and checkpoints opens
- **THEN** historical fields and checkpoints survive unchanged and the first new insertion uses 1

#### Scenario: Interrupted upgrade

- **WHEN** schema publication fails partway through
- **THEN** reopening sees the complete old schema and can retry the upgrade

#### Scenario: Existing watermark

- **WHEN** a versioned database reopens after all rows expire
- **THEN** it retains the previous watermark and rejects a missing state row instead of resetting it

#### Scenario: Old writer

- **WHEN** a legacy writer omits batch_id
- **THEN** the insert fails without creating a new historical row

### Requirement: Formatting-independent schema compatibility

Opening a supported version 1 database SHALL ignore insignificant spacing, line breaks, indentation, SQL keyword case and comments outside literals in the database_state and events_require_batch definitions. Either definition MAY end in one optional semicolon. Validation SHALL preserve token boundaries, operators, values, quoted strings and the required schema semantics. Ordinary validation SHALL use a read transaction without trial writes or migration.

#### Scenario: Existing database across formatting changes

- **WHEN** either the stored or the application's expected definitions differ only in formatting
- **THEN** reopening preserves the version, historical rows, identities, CRCs, payloads, batch assignments, checkpoints and watermark, and allocation continues with the next number

#### Scenario: State table constraints

- **WHEN** the strict main database_state table has a different column layout, key, nullability, default, singleton id check or nonnegative watermark check
- **THEN** opening fails with a database error even if the present row looks valid

#### Scenario: Insertion guard

- **WHEN** the required BEFORE INSERT trigger on events is missing, targets another table or differs in timing, operation, condition or abort action
- **THEN** opening fails with a database error even if the trigger name is correct

#### Scenario: Concurrent reopen

- **WHEN** a writer holds a reserved SQLite writer slot in WAL mode
- **THEN** schema validation can read the committed version 1 view without reserving that slot

#### Scenario: Optional final terminator

- **WHEN** one definition ends with a single semicolon surrounded by whitespace or comments and its counterpart omits it
- **THEN** comparison succeeds in either order, including after the trigger's END

#### Scenario: Significant semicolons

- **WHEN** the definitions differ in a trigger body terminator or a semicolon inside a string literal
- **THEN** comparison fails even if either statement has a final terminator

#### Scenario: Repeated trailing terminators

- **WHEN** a definition has multiple trailing semicolons, including ones separated by comments
- **THEN** it matches neither the unterminated form nor the form with one terminator
