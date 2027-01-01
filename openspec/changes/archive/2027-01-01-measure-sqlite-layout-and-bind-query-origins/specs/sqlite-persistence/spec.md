## MODIFIED Requirements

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

## ADDED Requirements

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
