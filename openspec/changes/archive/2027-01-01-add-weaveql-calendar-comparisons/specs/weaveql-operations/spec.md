## MODIFIED Requirements

### Requirement: Comparison typing

Equality, inequality and the four ordering comparisons SHALL require exactly two compatible comparable values. Scalars and recursively comparable tuples qualify. Lists and records do not. For comparison only, convert a timestamp paired with a date or time of day to that local component, independently per chain edge, membership position or tuple leaf. Comparisons return Boolean, nullable if either operand or a compared tuple component can be NULL.

#### Scenario: Ordered key

- **WHEN** a tuple of integer, UUID and integer is compared to another with matching positions
- **THEN** the result is non-null Boolean

#### Scenario: Nullable member

- **WHEN** one corresponding tuple member is NULL
- **THEN** the comparison result is nullable Boolean

#### Scenario: Mismatched key

- **WHEN** tuple lengths differ or UUID is compared to text
- **THEN** analysis reports type_mismatch

## ADDED Requirements

### Requirement: Calendar component extraction and compatibility

Explicit date and time-of-day extraction SHALL accept timestamps, retain nullability and lift over aligned collections. Calendar values SHALL NOT participate in arithmetic or compare with each other across calendar types, numbers, durations, text or severity. A list still requires a common element type independently of comparison compatibility.

#### Scenario: Calendar components

- **WHEN** a timestamp or timestamp collection is projected to date or time of day
- **THEN** the result retains nullability and alignment and uses the offset at each instant

#### Scenario: Mixed chain

- **WHEN** a date is below a timestamp that is below NOW
- **THEN** the first edge compares dates and the second compares absolute instants

#### Scenario: Unsupported calendar operands

- **WHEN** an expression compares a date with a time of day or performs arithmetic on either type
- **THEN** analysis rejects it while UTC timestamp and duration arithmetic remains unchanged

#### Scenario: Comparison versus construction

- **WHEN** a timestamp matches a singleton date list
- **THEN** the result agrees with scalar equality but a single mixed timestamp and date list remains invalid
