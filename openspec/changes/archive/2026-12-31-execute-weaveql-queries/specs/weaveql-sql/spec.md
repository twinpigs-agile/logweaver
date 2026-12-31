## MODIFIED Requirements

### Requirement: Portable compilation

A virtual generator SHALL accept either an analyzed program or a complete analyzed search plus execution time and delivery context without a connection. SQLite SHALL emit one deterministic read-only statement with owned typed parameters in contiguous numbered order starting at one, with every slot referenced and fixed schema identifiers. Preserve event order with utc_ns for time, length(blob) AS attachment_size in place of content and ingestion_id last. Report structured generation failures.

#### Scenario: Independent ownership

- **WHEN** the input contains quotes, embedded zeros, UUIDs or binary data and is destroyed
- **THEN** the result retains exact bind values and no input name becomes SQL syntax

#### Scenario: Invalid representation

- **WHEN** a limit exceeds INT64_MAX or delivery coordinates are inconsistent
- **THEN** compilation reports the corresponding diagnostic

#### Scenario: Unsupported list representation

- **WHEN** a reduction must return a list computed separately for each event as a single SQLite cell
- **THEN** the generator reports unsupported_shape without silently flattening the result

#### Scenario: Backend size limit

- **WHEN** the compiler needs more than 32766 numbered slots
- **THEN** the SQLite generator reports a backend limit without truncating the selection

#### Scenario: Presence only

- **WHEN** a predicate tests the presence of FIRST of aligned PID and literal pairs
- **THEN** the unused literal consumes no slot and every numbered parameter has an owned value

#### Scenario: Binary predicates

- **WHEN** a predicate matches the original blob
- **THEN** the main result delivers only its format and byte length
