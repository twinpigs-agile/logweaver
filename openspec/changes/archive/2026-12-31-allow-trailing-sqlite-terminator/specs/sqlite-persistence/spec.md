# Spec Delta

## MODIFIED Requirements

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
