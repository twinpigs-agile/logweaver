# WeaveQL operations Specification

## Purpose

Specify static arity and result typing only. Read the tables after [collection lifting](../weaveql-types/spec.md). See [SQL generation](../weaveql-sql/spec.md) for runtime behavior.

## Requirements

### Requirement: Scalar signatures

The analyzer SHALL enforce these signatures. Numeric means integer or real. Common numeric arithmetic results promote to real when an operand is real. Comparison compatibility does not require arithmetic conversion. Ordinary numeric, logical and text functions accept literal NULL in typed positions and propagate operand nullability. Null checks always return non-null Boolean. No implicit text, Boolean, temporal, severity or UUID conversions apply.

#### Scenario: Nullable arithmetic

- **WHEN** an integer and NULL are added
- **THEN** the result is a nullable integer

#### Scenario: Incompatible kinds

- **WHEN** a text literal is used as a Boolean
- **THEN** analysis reports type_mismatch

### Requirement: Numeric operations

Numeric operations SHALL follow these scalar signatures.

| Operation | Operand count and types | Result |
| --- | --- | --- |
| add, subtract, multiply | 2 numeric | common numeric |
| divide, power | 2 numeric | real |
| modulo | 2 integer | integer |
| negate, abs, floor, ceil | 1 numeric | same numeric kind |
| round | 1 numeric and optional integer precision | numeric kind of first operand |
| sqrt | 1 numeric | real |

#### Scenario: Numeric widening

- **WHEN** a real is added to an integer
- **THEN** the result is real and both original operand types remain visible

#### Scenario: Invalid precision

- **WHEN** round receives a real second argument
- **THEN** type_mismatch identifies the integer precision requirement

### Requirement: Logical operations

Boolean operations and NULL checks SHALL use these signatures.

| Operation | Operand count and types | Result |
| --- | --- | --- |
| AND, OR | at least 2 Boolean | Boolean |
| NOT | 1 Boolean | Boolean |
| IS NULL, IS NOT NULL | 1 value | non-null Boolean |

#### Scenario: Nullable Boolean

- **WHEN** OR combines a Boolean with NULL
- **THEN** the result is nullable Boolean while testing it for NULL gives non-null Boolean

#### Scenario: Too few operands

- **WHEN** AND receives only one Boolean
- **THEN** analysis reports invalid_arity

### Requirement: Text and composite operations

The following operations SHALL enforce the indicated arities and types.

| Operation | Operand count and types | Result |
| --- | --- | --- |
| contains, starts_with, ends_with, like | 2 text | Boolean |
| concat | at least 2 text | text |
| lower, upper, trim | 1 text | text |
| substring | text, integer and optional integer | text |
| length | 1 text, binary or list | integer |
| list, tuple | zero or more expressions | composite per the type rules |

#### Scenario: Binary length

- **WHEN** length receives a binary attachment
- **THEN** its result type is integer

#### Scenario: Invalid substring

- **WHEN** substring has a text starting position
- **THEN** the second operand fails its integer check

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

### Requirement: Arithmetic failure nullability

Scalar and lifted arithmetic SHALL mark potentially overflowing addition, subtraction, multiplication, integer and duration negation, integer absolute value, division, modulo, square root and power nullable even with required operands. Preserve result kinds. Signed temporal overflow and zero divisors produce NULL at execution.

#### Scenario: Nullable calculation

- **WHEN** a required timestamp and duration are added
- **THEN** the result is a nullable timestamp without evaluation

#### Scenario: Failed boundary

- **WHEN** a duration multiplication overflows inside a required time bound
- **THEN** the comparison cannot select a row

### Requirement: Exact numeric comparison

All numeric comparisons SHALL use mathematical equality and ordering of the represented signed integer and finite double values. Apply this to each chain edge, recursive tuple position, membership test and comparison of selected values. Preserve existing NULL rules.

#### Scenario: Rounded neighbor

- **WHEN** integer 9007199254740993 is compared with real 9007199254740992.0
- **THEN** it is greater and unequal in either operand order with the corresponding reversed relation

#### Scenario: Equal values

- **WHEN** integer 1 and real 1.0 are compared
- **THEN** equality is true and neither value is less than the other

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

### Requirement: Integer bit operations and unary plus

Unary plus SHALL preserve numeric and duration values. Bitwise operations SHALL accept integers only, propagate NULL and operate on signed 64-bit patterns. Shifts outside 0 through 63 return NULL. Right shift sign-extends and left shift discards high bits.

#### Scenario: Invalid shift

- **WHEN** the count is 64
- **THEN** the expression evaluates to NULL

### Requirement: Comparison-local NOCASE

NOCASE SHALL affect only the marked comparison, membership or text match, including textual tuple components. Reject modifiers without any textual comparison. Preserve numeric precision, source alignment and NULL propagation.

#### Scenario: Text tuple

- **WHEN** hostname and PID membership uses NOCASE
- **THEN** case handling applies only to hostname and the integer comparison remains exact
