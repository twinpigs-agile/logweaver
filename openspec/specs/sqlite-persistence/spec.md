# SQLite persistence Specification

## Purpose

Persist [validated snapshots](../ring-snapshots/spec.md) in one local logweaver.db. Support database-local event ingestion order with direct initialization and validation of the current schema.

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

Events SHALL store storage_id (16 bytes, big-endian high then low), counter, original record_crc, ring, received_ns, time_base, monotonic_ns, indexed utc_ns, hostname, process, pid, tid, severity, tag, message, format, blob and nullable utc_offset_minutes. Unique indexed ingestion_id is outside identity, record and CRC. Use signed int64, length-aware text and binary blobs. UTC is time_base + monotonic_ns. Sample reception UTC once per snapshot.

#### Scenario: Time disorder

- **WHEN** one snapshot spans midnight and contains a late event
- **THEN** all events enter the same table with their individual calculated UTC and one reception timestamp

#### Scenario: Binary round trip

- **WHEN** a tag contains embedded zeros and an attachment contains arbitrary bytes
- **THEN** reopening preserves those fields and the original CRC

### Requirement: Atomic publication

A nonempty snapshot SHALL commit all new events and the corresponding per-UUID, per-ring checkpoint at the greatest processed counter with its authoritative original CRC, including duplicate or discarded tails in one transaction. Publish individual ingestion identifiers and watermark in that same transaction. Prepared statements consume borrowed records directly. A failed transaction rolls back. Empty input does nothing.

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

The internal database API SHALL expose last_ingestion_id from a singleton independent of source counters and surviving rows. After BEGIN IMMEDIATE each nonempty store SHALL read it once and publish one update only if rows were inserted. Assign consecutive positive signed 64-bit ingestion_id values in snapshot iteration order only to newly inserted events including replacements. Use checked local arithmetic without extra per-event statements, allocations or payload copies.

#### Scenario: First and subsequent groups

- **WHEN** a new database receives three records together and another snapshot later
- **THEN** the initial watermark is zero, the first records receive 1, 2 and 3, and the next insertion receives 4

#### Scenario: No new rows

- **WHEN** a snapshot is empty, already committed or consists entirely of discarded collisions or exact checkpoint evidence
- **THEN** no identifier is consumed, checkpoint progress remains possible and empty input skips even the watermark read

#### Scenario: Mixed retry

- **WHEN** existing and new identities arrive together with a new replacement diagnostic
- **THEN** only the new rows consume consecutive identifiers and prior assignments and authoritative CRCs remain intact

#### Scenario: Writer coordination

- **WHEN** two connections take turns committing insertions to one database
- **THEN** they observe the same watermark and assign disjoint increasing ranges in commit order

#### Scenario: Exhaustion

- **WHEN** the watermark reaches INT64_MAX before or during a snapshot
- **THEN** duplicates and collisions remain processable but any required new row fails the entire transaction with a database error without wrapping

#### Scenario: Retry after rollback

- **WHEN** publication failed after assigning numbers
- **THEN** retry can reuse those numbers and starts immediately above the committed watermark

#### Scenario: Indexed interval

- **WHEN** a reader selects ingestion_id greater than a lower bound and at most an upper bound
- **THEN** the integer primary key supports retrieving exactly the surviving rows in that interval regardless of timestamps

#### Scenario: Strict page boundaries

- **WHEN** a limited page ends inside one transaction
- **THEN** an indexed ascending search above the last identifier or descending search below it resumes without duplicates or omissions across gaps

#### Scenario: Fixed watermark

- **WHEN** later commits include earlier event times
- **THEN** indexed selection at or below a captured watermark excludes them and the next interval includes them

### Requirement: Formatting-independent schema compatibility

SQLite SHALL compare definitions by token for the current version 5 events and database_state tables. Ignore spacing, line breaks, indentation, keyword case, comments outside literals and one optional final semicolon on either side. Preserve token boundaries, operators, values, quoted strings and required constraints. Ordinary reopen SHALL use a read transaction without trial writes or migration.

#### Scenario: Existing database across formatting changes

- **WHEN** the stored version 5 definitions and the application's expected definitions differ only in formatting
- **THEN** reopening preserves the version, historical rows, identities, CRCs, payloads, ingestion assignments, checkpoints and watermark, and allocation continues with the next number

#### Scenario: State table constraints

- **WHEN** the strict main database_state table has a different column layout, key, nullability, default, singleton id check or nonnegative watermark check
- **THEN** opening fails with a database error even if the present row looks valid

#### Scenario: Ingestion constraints

- **WHEN** the event definition permits stored zero or NULL identifiers, declares a default or a different type, or lacks the declared integer primary key
- **THEN** version 5 validation rejects the database even if current row values look valid

#### Scenario: Insertion guard

- **WHEN** the version 5 events definition omits or weakens the severity range check
- **THEN** opening fails with a database error even if all current severities are in range

#### Scenario: Concurrent reopen

- **WHEN** a writer holds a reserved SQLite writer slot in WAL mode
- **THEN** schema validation can read the committed version 5 view without reserving that slot

#### Scenario: Optional final terminator

- **WHEN** one definition ends with a single semicolon surrounded by whitespace or comments and its counterpart omits it
- **THEN** comparison succeeds in either order, including after the trigger's END

#### Scenario: Significant semicolons

- **WHEN** the definitions differ in a trigger body terminator or a semicolon inside a string literal
- **THEN** comparison fails even if either statement has a final terminator

#### Scenario: Repeated trailing terminators

- **WHEN** a definition has multiple trailing semicolons, including ones separated by comments
- **THEN** it matches neither the unterminated form nor the form with one terminator

### Requirement: Current schema initialization and reopening

SQLite SHALL initialize only an empty database with user_version 0 and no schema objects. Under writer ownership it SHALL recheck the schema and directly publish user_version 5 with the current STRICT tables in one transaction. Require integer severity from trace 0 through system 7. Existing databases MUST have the current version, layout and consistent watermark. Reject incompatible files without conversion, replacement or modification.

#### Scenario: First open

- **WHEN** a new database opens
- **THEN** it has version 5, empty rowid events and WITHOUT ROWID checkpoints, a unique source identity, UTC and covering indexes, positive non-null ingestion_id INTEGER PRIMARY KEY and a singleton database_state.last_ingestion_id initially zero

#### Scenario: Superseded or future layout

- **WHEN** a nonempty unversioned database, a version 1, 2, 3 or 4 database, a newer version or a conflicting version 5 layout opens
- **THEN** opening returns a database error with the file intact, without assigning identifiers or translating levels

#### Scenario: Existing watermark

- **WHEN** version 5 reopens after some or all rows expire
- **THEN** surviving events, identifiers, levels, checkpoints and previous watermark persist and missing or inconsistent state causes an error

#### Scenario: Numeric severity order

- **WHEN** all eight named levels are stored and read in ascending numeric order
- **THEN** the result is trace, debug, info, warning, error, critical, fatal and system in that order

### Requirement: Effective range indexes

Schema 5 SHALL require three non-partial indexes on events, unique events_identity(storage_id, counter), non-unique events_utc_ns(utc_ns) and non-unique events_cover(ingestion_id, utc_ns, severity). Each MUST have exactly the listed ordinary key columns in order with effective BINARY collation. Ignore auxiliary columns, ordering direction, formatting and whether BINARY is explicit. A mismatch SHALL raise a database error without changing the file.

#### Scenario: Equivalent traversal

- **WHEN** a current database uses implicit or explicit BINARY in either direction and SQLite includes auxiliary primary key columns
- **THEN** reopening accepts all required indexes and ordinary ordered ingestion and UTC intervals support indexed range searches including limited pages

#### Scenario: Incompatible keys

- **WHEN** any required index is missing, partial, has wrong uniqueness, uses an expression, the wrong column, extra keys, NOCASE or RTRIM
- **THEN** reopening rejects the database with its original schema and contents intact

### Requirement: Original offset constraint

The nullable INTEGER utc_offset_minutes column SHALL enforce the inclusive range -1439 through 1439. Incompatible definitions, including a changed sign or weakened constraint, must fail reopening. Unknown offsets map to NULL.

#### Scenario: Zero and unknown

- **WHEN** one UTC and one unknown source are persisted
- **THEN** the first row stores zero and the second SQL NULL

### Requirement: Explicit event keys and persistent instance identity

SQLite SHALL explicitly assign ingestion_id from the transactional watermark, never from automatic rowid allocation. Generate one platform UUID in the creation transaction and store database_id as a non-null 16-byte big-endian BLOB in database_state. Require the platform UUID version and variant, return it together with the committed watermark and preserve it across writes, maintenance and reopen.

#### Scenario: Retention to zero

- **WHEN** all events expire and a new event arrives after restart
- **THEN** the UUID is unchanged and the new key exceeds the old watermark

#### Scenario: Copy and replacement

- **WHEN** a closed database is copied and a fresh one is created at its previous path
- **THEN** the copy keeps the old UUID and the fresh instance has a different UUID

#### Scenario: Invalid identifier

- **WHEN** the singleton is missing, its UUID representation is invalid or its watermark trails a stored ID
- **THEN** both writer and reader reject the file without repair
