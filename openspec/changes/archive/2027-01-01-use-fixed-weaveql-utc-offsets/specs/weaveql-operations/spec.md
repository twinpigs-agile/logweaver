## MODIFIED Requirements

### Requirement: Calendar component extraction and compatibility

Explicit date and time-of-day extraction SHALL accept timestamps, retain nullability and lift over aligned collections. Calendar values SHALL NOT participate in arithmetic or compare with each other across calendar types, numbers, durations, text or severity. A list still requires a common element type independently of comparison compatibility.

#### Scenario: Calendar components

- **WHEN** a timestamp or timestamp collection is projected to date or time of day
- **THEN** the result retains nullability and alignment and uses the same execution offset at every instant

#### Scenario: Mixed chain

- **WHEN** a date is below a timestamp that is below NOW
- **THEN** the first edge compares dates and the second compares absolute instants

#### Scenario: Unsupported calendar operands

- **WHEN** an expression compares a date with a time of day or performs arithmetic on either type
- **THEN** analysis rejects it while UTC timestamp and duration arithmetic remains unchanged

#### Scenario: Comparison versus construction

- **WHEN** a timestamp matches a singleton date list
- **THEN** the result agrees with scalar equality but a single mixed timestamp and date list remains invalid

#### Scenario: Fixed throughout the year

- **WHEN** events occur at 11:00 UTC in March and October and the offset is +60
- **THEN** both compare equal to noon
