## MODIFIED Requirements

### Requirement: Portable compilation

A virtual generator SHALL accept either an analyzed program or a complete analyzed search plus execution time and delivery context without a connection. SQLite SHALL emit one deterministic read-only statement with owned typed parameters in contiguous numbered order starting at one, with every slot referenced and fixed schema identifiers. Return the 17 public fields in schema order with utc_ns for time and ingestion_id last as metadata. Report structured generation failures.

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

## ADDED Requirements

### Requirement: Recursive SQL values

The compiler SHALL align comparison operands and membership rows by W1 recursive common types, including numeric promotion, preserving tuple presence independently of nullable components. Use adjacent common types for chains. Keep logical positions in lists and reductions.

#### Scenario: Compatible absent components

- **WHEN** ((1,2),5,NULL) is compared for equality or membership against (NULL,5,(7,8))
- **THEN** the result and its negation are unknown

#### Scenario: Known difference

- **WHEN** ((1,2),3) is compared with (NULL,4)
- **THEN** equality is false and inequality is true

#### Scenario: Composite presence

- **WHEN** a list contains an absent tuple followed by a tuple of NULLs
- **THEN** FIRST is absent, LAST is present and extrema skip only the absent tuple

### Requirement: Explicit list tables

SQLite SHALL support lists beyond 500 terms within parameter and connection limits using ordered positions, retaining duplicates, correlation, empty lists and NULL values.

#### Scenario: Long list

- **WHEN** a 501-element list includes a final matching value
- **THEN** membership sees that position and LAST returns the final value
