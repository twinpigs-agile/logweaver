## MODIFIED Requirements

### Requirement: Portable compilation

A connection-free virtual generator SHALL accept an analyzed program or search with execution time and delivery context. SQLite SHALL emit one deterministic read-only statement with owned typed parameters in contiguous numbered order starting at one, with every slot referenced and fixed schema identifiers. Project ingestion_id and utc_ns together in requested ingestion ID order. Use utc_ns for time. Preserve required predicate and nested fields. Report structured generation failures.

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
- **THEN** the predicate uses the bytes and the main result delivers only matching ID and UTC pairs

#### Scenario: Non-monotonic event time

- **WHEN** two outer events have equal or decreasing occurrence times
- **THEN** both columns come from the same row and only ingestion ID determines retrieval order and seek positions
