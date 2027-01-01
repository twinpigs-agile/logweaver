## MODIFIED Requirements

### Requirement: Mandatory time extraction

Analysis SHALL inspect mandatory main conjuncts recursively through AND only. For each binary ordered comparison, equality or chain edge between the current time or its direct date component and an independent timestamp or date, record the oriented symbolic bound and inclusivity. Equality contributes both inclusive bounds. Retain the complete typed predicate including non-extractable edges. Require a lower bound or report missing_time_lower_bound.

#### Scenario: Equivalent directions

- **WHEN** start <= time < NOW or NOW > time >= start is mandatory
- **THEN** both produce inclusive start and exclusive NOW

#### Scenario: Mixed dependence

- **WHEN** start <= time < FIRST(errors.time) has independent start
- **THEN** only start enters scope and the nullable comparison remains in the main filter

#### Scenario: Optional filter

- **WHEN** the only lower constraint occurs under OR, under NOT or within a nested query
- **THEN** the program lacks a mandatory lower bound

#### Scenario: Daily recurrence

- **WHEN** the only lower comparison involves a time of day
- **THEN** analysis reports missing_time_lower_bound

#### Scenario: Calendar scope

- **WHEN** the current event date equals an independent date
- **THEN** both symbolic bounds constrain nested selections and the main history

#### Scenario: Invalid calendar components

- **WHEN** analysis encounters a nonexistent Gregorian date or a time outside the half-open wall-clock day
- **THEN** it reports a literal diagnostic before executing SQL
