## MODIFIED Requirements

### Requirement: SQLite expressions

SQLite SHALL preserve adjacent chain comparisons, three-valued predicates, signed integer temporal precision, real division and ascending severity. Reject silent representation changes. Bind external values as data. Apply native ASCII case handling only to text leaves marked NOCASE. By default use binary equality and ordering, literal substring matching, case-sensitive patterns and explicit lengths.

#### Scenario: Checked arithmetic

- **WHEN** an integer temporal result overflows or division uses zero
- **THEN** the result is NULL

#### Scenario: Text with zeros

- **WHEN** text contains an embedded zero followed by a percent sign
- **THEN** literal matching can find the percent sign independently of wildcard matching

#### Scenario: UTF-8 positions

- **WHEN** substring starts at position three in text containing an ASCII letter, a zero byte, a two-byte UTF-8 character and two ASCII characters
- **THEN** the third character is the entire two-byte character and the length of the text is five

#### Scenario: Negative operands

- **WHEN** an integer is divided by two and a negative integer is reduced modulo three
- **THEN** division can return a fractional result and the remainder follows the sign of the dividend

#### Scenario: Text supplied by a caller

- **WHEN** a parameter contains quotes or SQL punctuation
- **THEN** the value occupies a binding slot without contributing SQL syntax

## ADDED Requirements

### Requirement: Per-event calendar projections

SQLite SHALL use each selected source offset for local_time projections and retain the execution parameter for time. Preserve integer precision, NULL and narrow nested field dependencies.

#### Scenario: Project a selected event

- **WHEN** a query extracts the date of FIRST(events).local_time
- **THEN** SQLite uses the timestamp and offset of the same event without loading its blob
