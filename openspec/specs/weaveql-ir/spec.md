# WeaveQL intermediate representation Specification

## Purpose

Define in-memory construction and traversal independently of semantic validity. Operation names identify IR opcodes. This capability defines neither a textual grammar nor evaluation or database behavior.

## Requirements

### Requirement: Program and query structure

A program SHALL preserve ordered named expression bindings and one main query. Each query can carry an optional source, ordered projections with optional aliases, optional WHERE, ordered grouping expressions, optional HAVING, ordered sort expressions with directions and an optional unsigned 64-bit limit. Omitted source denotes the event collection. Empty projections denote the entire input row. Default ordering direction is ascending.

#### Scenario: Default query

- **WHEN** a query is constructed with no clauses
- **THEN** the source and limit are absent and all event fields are requested

#### Scenario: Zero limit

- **WHEN** a nested query explicitly requests zero
- **THEN** the IR preserves zero as distinct from an absent limit

### Requirement: Recursive expression ownership

Expressions SHALL distinguish scalar literals, field references, variables, ordered opcode operands, nested queries and explicit field access. A named field differs from a string literal, a variable and a predefined field even with the same spelling. Copies own mutable literal bytes, names and operand vectors and may share immutable recursive targets. Variant traversal must reach nested sources, operands, projections and clauses without executing them.

#### Scenario: Copied binary literal

- **WHEN** the original program and its embedded-zero string and binary vectors are changed or destroyed
- **THEN** the copy retains the original bytes and its nested expressions remain accessible

#### Scenario: Composite expression

- **WHEN** an ordered tuple of three fields is compared with a tuple of variables
- **THEN** visitation sees each operand in construction order

#### Scenario: Invalid yet representable

- **WHEN** an addition is constructed with one operand
- **THEN** the IR retains that operand and the [analyzer](../weaveql-analysis/spec.md) rejects the arity

### Requirement: Separate time context

Time and duration operands SHALL use signed 64-bit integer nanoseconds. A separate query context carries a shared inclusive UTC lower bound, optional exclusive upper bound and NOW sample for the main query and nested queries. Explicit time comparisons remain ordinary operations. Analysis does not inject a filter or evaluate the sample.

#### Scenario: Unbounded interval

- **WHEN** a context omits its upper endpoint
- **THEN** it represents a scope beginning at the inclusive lower endpoint with no upper bound

#### Scenario: Independent contexts

- **WHEN** two different NOW samples accompany the same program
- **THEN** the variable and predicate nodes remain unchanged
