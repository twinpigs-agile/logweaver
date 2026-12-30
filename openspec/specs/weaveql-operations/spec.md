# WeaveQL operations Specification

## Purpose

Specify static arity and result typing only. Read the tables after [collection lifting](../weaveql-types/spec.md). Entries do not prescribe runtime arithmetic, collation, NULL truth tables or syntax.

## Requirements

### Requirement: Scalar signatures

The analyzer SHALL enforce these signatures. Numeric means integer or real. Common numeric results promote to real when an operand is real. Arithmetic, logical and text functions accept literal NULL in typed positions and propagate operand nullability. Null checks always return non-null Boolean. No implicit text, Boolean or UUID conversions apply.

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

Equality, inequality and the four ordering comparisons SHALL require exactly two compatible comparable values. Scalars and recursively comparable tuples qualify. Lists and records do not. Comparisons return Boolean, nullable if either operand or a compared tuple component can be NULL.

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

IN and NOT IN SHALL require two operands. The right operand is consumed as a list or collection independently of the left source. A single-column record contributes its field type and a multi-column record an ordered tuple. The probe and candidate must merge to a comparable type. Result nullability follows comparison and nullable input sequences. EXISTS requires exactly one list or collection and returns non-null Boolean.

#### Scenario: Projected membership

- **WHEN** a hostname and PID tuple is tested against a subquery selecting text then integer
- **THEN** the result is Boolean

#### Scenario: Nullable candidates

- **WHEN** an integer probe is tested against a list containing NULL and a real
- **THEN** the result is nullable Boolean

#### Scenario: Wrong projection width

- **WHEN** a scalar PID is tested against two projected columns
- **THEN** the membership operation fails with type_mismatch

#### Scenario: Existence

- **WHEN** EXISTS receives an empty list
- **THEN** analysis returns Boolean without evaluating a truth value

#### Scenario: Scalar existence

- **WHEN** EXISTS receives a NULL literal
- **THEN** analysis rejects the non-sequence argument

### Requirement: Aggregate signatures

Aggregates SHALL reduce an explicit sequence by element type or otherwise operate on the current group.

| Operation | Operands | Result |
| --- | --- | --- |
| COUNT | zero or one | non-null integer |
| SUM | one numeric input | nullable same kind |
| AVG | one numeric input | nullable real |
| MIN, MAX | one comparable input | nullable input value or element |
| FIRST, LAST, SINGLE | one explicit sequence | nullable element |

#### Scenario: Empty typed sequence

- **WHEN** COUNT and FIRST are applied separately to a zero-limit event query
- **THEN** COUNT yields integer and FIRST yields a nullable event record

#### Scenario: Projected reduction

- **WHEN** MAX consumes a named integer projection of a bound subquery
- **THEN** the result is a nullable integer without collection identity

#### Scenario: Bad aggregate

- **WHEN** AVG consumes a text projection or FIRST consumes a scalar
- **THEN** analysis reports type_mismatch
