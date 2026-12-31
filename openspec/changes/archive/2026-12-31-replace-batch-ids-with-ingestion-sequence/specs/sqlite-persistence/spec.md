## MODIFIED Requirements

### Requirement: Logical fields

Each event SHALL store storage_id as 16 bytes (high half first, both big-endian), counter, original record_crc, ring, received_ns, time_base, monotonic_ns, indexed utc_ns, hostname, process, pid, tid, severity, tag, message, format and blob. Unique indexed ingestion_id lies outside the source record, CRC and identity. Numeric values are signed 64-bit integers. Preserve explicit text byte lengths and binary blobs. Event UTC equals time_base + monotonic_ns. Sample reception UTC once per snapshot.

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
- **THEN** the unique events_ingestion_id index supports retrieving exactly the surviving rows in that interval regardless of timestamps

#### Scenario: Strict page boundaries

- **WHEN** a limited page ends inside one transaction
- **THEN** an indexed ascending search above the last identifier or descending search below it resumes without duplicates or omissions across gaps

#### Scenario: Fixed watermark

- **WHEN** later commits include earlier event times
- **THEN** indexed selection at or below a captured watermark excludes them and the next interval includes them

### Requirement: Focused schema upgrade

SQLite SHALL atomically initialize or upgrade unversioned and version 1 databases to user_version 2. Preserve STRICT and WITHOUT ROWID events, source columns, keys, UTC index and checkpoints. Replace any prior ordering metadata with ingestion_id INTEGER NOT NULL CHECK (ingestion_id >= 1), a unique index and a singleton database_state.last_ingestion_id initialized to the surviving row count. Reject inconsistent layouts and unsupported versions.

#### Scenario: Previous database

- **WHEN** an unversioned database containing events and checkpoints opens
- **THEN** historical fields and checkpoints survive unchanged, rows receive 1 through N by received_ns, storage_id, counter and new numbering starts at N+1

#### Scenario: Intermediate database

- **WHEN** version 1 contains shared or zero batch_id values
- **THEN** rows receive 1 through N by batch_id, storage_id, counter with original fields and checkpoints intact and obsolete ordering objects removed

#### Scenario: Interrupted upgrade

- **WHEN** schema publication fails partway through
- **THEN** reopening sees the complete old schema and can retry the upgrade

#### Scenario: Existing watermark

- **WHEN** a version 2 database reopens after some or all rows expire
- **THEN** it retains surviving identifiers and the previous watermark and rejects a missing state row instead of resetting it

#### Scenario: Old writer

- **WHEN** a legacy writer omits ingestion_id or supplies a nonpositive or repeated identifier
- **THEN** the insert fails without creating a new historical row

### Requirement: Formatting-independent schema compatibility

SQLite SHALL compare definitions by token for version 2 events and database_state and for version 1 state and insertion guard before migration. Ignore spacing, line breaks, indentation, keyword case, comments outside literals and one optional final semicolon on either side. Preserve token boundaries, operators, values, quoted strings and required constraints. Ordinary reopen SHALL use a read transaction without trial writes or migration.

#### Scenario: Existing database across formatting changes

- **WHEN** the stored version 2 definitions and the application's expected definitions differ only in formatting
- **THEN** reopening preserves the version, historical rows, identities, CRCs, payloads, ingestion assignments, checkpoints and watermark, and allocation continues with the next number

#### Scenario: State table constraints

- **WHEN** the strict main database_state table has a different column layout, key, nullability, default, singleton id check or nonnegative watermark check
- **THEN** opening fails with a database error even if the present row looks valid

#### Scenario: Ingestion constraints

- **WHEN** the event identifier allows zero, NULL, a default or a different type, or its index is missing, partial, non-unique or on the wrong columns
- **THEN** version 2 validation rejects the database even if current row values look valid

#### Scenario: Insertion guard

- **WHEN** the version 1 BEFORE INSERT trigger on events is missing, targets another table or differs in timing, operation, condition or abort action
- **THEN** opening fails with a database error even if the trigger name is correct

#### Scenario: Concurrent reopen

- **WHEN** a writer holds a reserved SQLite writer slot in WAL mode
- **THEN** schema validation can read the committed version 2 view without reserving that slot

#### Scenario: Optional final terminator

- **WHEN** one definition ends with a single semicolon surrounded by whitespace or comments and its counterpart omits it
- **THEN** comparison succeeds in either order, including after the trigger's END

#### Scenario: Significant semicolons

- **WHEN** the definitions differ in a trigger body terminator or a semicolon inside a string literal
- **THEN** comparison fails even if either statement has a final terminator

#### Scenario: Repeated trailing terminators

- **WHEN** a definition has multiple trailing semicolons, including ones separated by comments
- **THEN** it matches neither the unterminated form nor the form with one terminator
