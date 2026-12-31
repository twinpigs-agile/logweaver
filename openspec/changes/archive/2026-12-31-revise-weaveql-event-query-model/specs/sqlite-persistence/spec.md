## REMOVED Requirements

### Requirement: Focused schema upgrade

**Reason**: ADR 0010 limits pre-release support to the current persistent formats.
**Migration**: Preserve incompatible files separately and initialize a new database at a fresh path.

## MODIFIED Requirements

### Requirement: Formatting-independent schema compatibility

SQLite SHALL compare definitions by token for the current version 3 events and database_state tables. Ignore spacing, line breaks, indentation, keyword case, comments outside literals and one optional final semicolon on either side. Preserve token boundaries, operators, values, quoted strings and required constraints. Ordinary reopen SHALL use a read transaction without trial writes or migration.

#### Scenario: Existing database across formatting changes

- **WHEN** the stored version 3 definitions and the application's expected definitions differ only in formatting
- **THEN** reopening preserves the version, historical rows, identities, CRCs, payloads, ingestion assignments, checkpoints and watermark, and allocation continues with the next number

#### Scenario: State table constraints

- **WHEN** the strict main database_state table has a different column layout, key, nullability, default, singleton id check or nonnegative watermark check
- **THEN** opening fails with a database error even if the present row looks valid

#### Scenario: Ingestion constraints

- **WHEN** the event identifier allows zero, NULL, a default or a different type, or its index is missing, partial, non-unique or on the wrong columns
- **THEN** version 3 validation rejects the database even if current row values look valid

#### Scenario: Insertion guard

- **WHEN** the version 3 events definition omits or weakens the severity range check
- **THEN** opening fails with a database error even if all current severities are in range

#### Scenario: Concurrent reopen

- **WHEN** a writer holds a reserved SQLite writer slot in WAL mode
- **THEN** schema validation can read the committed version 3 view without reserving that slot

#### Scenario: Optional final terminator

- **WHEN** one definition ends with a single semicolon surrounded by whitespace or comments and its counterpart omits it
- **THEN** comparison succeeds in either order, including after the trigger's END

#### Scenario: Significant semicolons

- **WHEN** the definitions differ in a trigger body terminator or a semicolon inside a string literal
- **THEN** comparison fails even if either statement has a final terminator

#### Scenario: Repeated trailing terminators

- **WHEN** a definition has multiple trailing semicolons, including ones separated by comments
- **THEN** it matches neither the unterminated form nor the form with one terminator

## ADDED Requirements

### Requirement: Current schema initialization and reopening

SQLite SHALL initialize only an empty database with user_version 0 and no schema objects. Under writer ownership it SHALL recheck the schema and directly publish user_version 3 with the current STRICT tables in one transaction. Require integer severity from trace 0 through system 7. Existing databases MUST have the current version, layout and consistent watermark. Reject incompatible files without conversion, replacement or modification.

#### Scenario: First open

- **WHEN** a new database opens
- **THEN** it has version 3, empty WITHOUT ROWID events and checkpoints, original identity, the UTC index, positive non-null integer ingestion_id with a unique index and a singleton database_state.last_ingestion_id initially zero

#### Scenario: Superseded or future layout

- **WHEN** a nonempty unversioned database, a version 1 or 2 database, a newer version or a conflicting version 3 layout opens
- **THEN** opening returns a database error with the file intact, without assigning identifiers or translating levels

#### Scenario: Existing watermark

- **WHEN** version 3 reopens after some or all rows expire
- **THEN** surviving events, identifiers, levels, checkpoints and previous watermark persist and missing or inconsistent state causes an error

#### Scenario: Numeric severity order

- **WHEN** all eight named levels are stored and read in ascending numeric order
- **THEN** the result is trace, debug, info, warning, error, critical, fatal and system in that order
