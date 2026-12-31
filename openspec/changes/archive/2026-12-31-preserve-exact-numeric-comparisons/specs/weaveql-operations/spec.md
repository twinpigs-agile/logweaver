## MODIFIED Requirements

### Requirement: Scalar signatures

The analyzer SHALL enforce these signatures. Numeric means integer or real. Common numeric arithmetic results promote to real when an operand is real. Comparison compatibility does not require arithmetic conversion. Ordinary numeric, logical and text functions accept literal NULL in typed positions and propagate operand nullability. Null checks always return non-null Boolean. No implicit text, Boolean, temporal, severity or UUID conversions apply.

#### Scenario: Nullable arithmetic

- **WHEN** an integer and NULL are added
- **THEN** the result is a nullable integer

#### Scenario: Incompatible kinds

- **WHEN** a text literal is used as a Boolean
- **THEN** analysis reports type_mismatch

## ADDED Requirements

### Requirement: Exact numeric comparison

All numeric comparisons SHALL use mathematical equality and ordering of the represented signed integer and finite double values. Apply this to each chain edge, recursive tuple position, membership test and comparison of selected values. Preserve existing NULL rules.

#### Scenario: Rounded neighbor

- **WHEN** integer 9007199254740993 is compared with real 9007199254740992.0
- **THEN** it is greater and unequal in either operand order with the corresponding reversed relation

#### Scenario: Equal values

- **WHEN** integer 1 and real 1.0 are compared
- **THEN** equality is true and neither value is less than the other
