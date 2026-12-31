## ADDED Requirements

### Requirement: Arithmetic failure nullability

Scalar and lifted arithmetic SHALL mark potentially overflowing addition, subtraction, multiplication, integer and duration negation, integer absolute value, division, modulo, square root and power nullable even with required operands. Preserve result kinds. Signed temporal overflow and zero divisors produce NULL at execution.

#### Scenario: Nullable calculation

- **WHEN** a required timestamp and duration are added
- **THEN** the result is a nullable timestamp without evaluation

#### Scenario: Failed boundary

- **WHEN** a duration multiplication overflows inside a required time bound
- **THEN** the comparison cannot select a row
