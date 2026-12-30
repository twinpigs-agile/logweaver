# Spec Delta

## MODIFIED Requirements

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

## ADDED Requirements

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
