# WeaveQL language Specification

## Purpose

Define textual programs, expressions and diagnostics. See the [grammar and reference](../../../docs/weaveql-language.md).

## Requirements

### Requirement: Owning textual input

The parser SHALL accept UTF-8 programs with program-wide LET declarations, one predicate and optional final semicolon, or a standalone expression. Build the existing IR with ASCII-insensitive identifiers, SQL comments, lists, tuples, event subqueries, field projections, ordered chains and the documented precedence. Reject main ordering and pagination clauses.

#### Scenario: Shared fields

- **WHEN** an anonymous event subquery projects hostname and PID together
- **THEN** the resulting tuple aligns both values to the same event source

#### Scenario: Candidates

- **WHEN** IN is followed by parenthesized candidates
- **THEN** one candidate is still a list and tuple candidates keep their component shapes

### Requirement: Exact literals and source diagnostics

The lexer and parser SHALL validate integer, finite real, UTF-8 string, binary, UUID, temporal and exact duration literals. Errors SHALL distinguish invalid syntax, invalid literals and resource limits. Preserve byte ranges and line and column positions through semantic checking.

#### Scenario: Invalid duration

- **WHEN** a duration cannot be represented as integral signed nanoseconds
- **THEN** the literal is rejected without rounding

#### Scenario: Unknown constant

- **WHEN** an expression uses an unknown severity
- **THEN** the diagnostic identifies the original spelling and its source span

### Requirement: Editorial diagnostics and complexity

Text input SHALL use zero-based half-open byte ranges and one-based UTF-8 scalar columns. Reject input beyond 1 MiB or 32767 tokens, expression nesting above 32, textual tree or dependency depth above 64 and expansion above 65536 nodes per expression.

#### Scenario: Unfinished predicate

- **WHEN** input ends where an operand is required
- **THEN** an incomplete expression diagnostic points at end of input

### Requirement: Temporal syntax

An @ prefix SHALL distinguish calendar values from arithmetic. Accept Gregorian dates, times with up to nine fractional second digits and combined timestamps with implicit, Z or signed HH:MM offset. Parse duration units w, d, h, m, s, ms, us, ns in decreasing order with an optional final decimal fraction.

#### Scenario: Elapsed window

- **WHEN** a user enters 1h30m
- **THEN** the IR holds exactly 5400000000000 duration nanoseconds

### Requirement: Literal and operator syntax

The language SHALL follow the documented W4 precedence, lexical forms and function signatures. Keep SQL apostrophe doubling, E escapes, X byte pairs and U UUIDs distinct. Fold ASCII identifiers only. Honor comments only outside literals.

#### Scenario: Separate expressions

- **WHEN** a line comment follows a quoted double hyphen
- **THEN** the text value retains both hyphens and lexing resumes after the line ending

### Requirement: Expression grouping boundaries

In programs and standalone expressions the parser SHALL require parentheses around a lower-precedence operand of a tighter operator. Prefix NOT binds below repeated postfix NULL tests and above AND and OR. A comparison, including its optional NOCASE, may be followed by NULL tests or logical operators. Reject a misplaced operator at its source span before type checking. Only ordering operators may chain.

#### Scenario: Logical comparison operands

- **WHEN** a comparison expects its right operand
- **THEN** TRUE = (NOT FALSE) parses and TRUE = NOT FALSE and TRUE = NOT FALSE = FALSE fail at NOT

#### Scenario: Repeated NULL tests

- **WHEN** a filter tests local_time IS NULL IS NOT NULL
- **THEN** the tests apply in sequence and comparing their result requires grouping, as in (local_time IS NULL) = TRUE

#### Scenario: Closed comparison

- **WHEN** arithmetic directly follows a parenthesized IN candidate list or a NOCASE modifier
- **THEN** parsing fails at the arithmetic operator

#### Scenario: Chain direction

- **WHEN** ordering changes direction in 1 < pid > 3
- **THEN** parsing retains both edges and analysis rejects the direction change
