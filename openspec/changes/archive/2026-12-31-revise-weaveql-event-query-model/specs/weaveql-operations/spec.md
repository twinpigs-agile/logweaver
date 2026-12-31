## MODIFIED Requirements

### Requirement: Scalar signatures

The analyzer SHALL enforce these signatures. Numeric means integer or real. Common numeric results promote to real when an operand is real. Ordinary numeric, logical and text functions accept literal NULL in typed positions and propagate operand nullability. Null checks always return non-null Boolean. No implicit text, Boolean, temporal, severity or UUID conversions apply.

#### Scenario: Nullable arithmetic

- **WHEN** an integer and NULL are added
- **THEN** the result is a nullable integer

#### Scenario: Incompatible kinds

- **WHEN** a text literal is used as a Boolean
- **THEN** analysis reports type_mismatch

### Requirement: Membership and existence

IN and NOT IN SHALL require two operands. The right operand is consumed as a list or collection independently of the left source. Use field collections or aligned tuples of fields for event membership. The probe and candidate must merge to a comparable type. Result nullability follows comparison and nullable input sequences. EXISTS requires exactly one list or collection and returns non-null Boolean.

#### Scenario: Projected membership

- **WHEN** a hostname and PID tuple is tested against an aligned tuple of hostname and PID collections
- **THEN** the result is Boolean

#### Scenario: Nullable candidates

- **WHEN** an integer probe is tested against a list containing NULL and a real
- **THEN** the result is nullable Boolean

#### Scenario: Wrong projection width

- **WHEN** a scalar PID is tested against a tuple of two fields
- **THEN** the membership operation fails with type_mismatch

#### Scenario: Existence

- **WHEN** EXISTS receives an empty list
- **THEN** analysis returns Boolean without evaluating a truth value

#### Scenario: Scalar existence

- **WHEN** EXISTS receives a NULL literal
- **THEN** analysis rejects the non-sequence argument

### Requirement: Aggregate signatures

Aggregates SHALL require exactly one explicit list or collection and consume its source identity. Zero arguments fail arity checks.

| Operation | Elements | Result |
| --- | --- | --- |
| COUNT | any | non-null integer |
| SUM | numeric | nullable same kind |
| AVG | numeric | nullable real |
| MIN, MAX | comparable including timestamp, duration and severity | nullable element |
| FIRST, LAST, SINGLE | any | nullable element |

#### Scenario: Empty typed sequence

- **WHEN** COUNT and FIRST are applied separately to a zero-limit event query
- **THEN** COUNT yields integer and FIRST yields a nullable event record

#### Scenario: Projected reduction

- **WHEN** MAX consumes a severity field collection
- **THEN** the result is nullable severity without collection identity

#### Scenario: Bad aggregate

- **WHEN** AVG consumes text elements or FIRST consumes a scalar
- **THEN** analysis reports invalid_aggregate

## ADDED Requirements

### Requirement: Temporal arithmetic

Temporal arithmetic SHALL use only these signatures with normal lifting and nullability. Untyped NULL cannot supply a temporal operand.

| Inputs | Result |
| --- | --- |
| timestamp + duration, duration + timestamp, timestamp - duration | timestamp |
| timestamp - timestamp, duration + duration, duration - duration, unary minus duration | duration |
| duration * integer, integer * duration | duration |
| duration / duration | real |

#### Scenario: Window

- **WHEN** a duration is subtracted from NOW
- **THEN** the result is a timestamp without evaluation

#### Scenario: Invalid addition

- **WHEN** an integer or timestamp is added to a timestamp
- **THEN** analysis reports incompatible types

### Requirement: Ordered chains

An ordered chain SHALL contain one or more operators and one more operand than operators. Only < and <= together or > and >= together qualify. Each adjacent pair must satisfy binary comparison typing. The Boolean result combines pair nullability, broadcasts scalars and preserves a single aligned collection source across the entire chain.

#### Scenario: Strict and inclusive edges

- **WHEN** three compatible comparisons alternate strictness in descending order
- **THEN** analysis retains four typed operands and three operators

#### Scenario: Broken chain

- **WHEN** directions mix, an equality occurs or a final operand is missing
- **THEN** analysis rejects the chain before evaluation
