# WeaveQL semantic analysis Specification

## Purpose

Resolve a complete [program](../weaveql-ir/spec.md) to independent typed expressions. This pass validates structure and types without folding constants, evaluating variables or executing a query.

## Requirements

### Requirement: Independent typed output

Successful analysis SHALL leave the input unchanged and retain resolved nodes, recursive result types, declaration order, source identities and query clauses independently of input lifetime. Variable references use declaration slots, fields use event schema slots. Built-ins remain distinct. The original IR carries no inferred types.

#### Scenario: Mutated nested query

- **WHEN** after analysis the original nested predicate and sort keys are cleared and their owner destroyed
- **THEN** the resolved schema, bounds, typed operands and references remain usable

#### Scenario: No evaluation

- **WHEN** an integer division has a literal zero divisor
- **THEN** analysis preserves both operands and infers a real result without attempting division

### Requirement: Binding scope and dependencies

All binding names SHALL be registered before resolution. Every binding, even unused, must resolve exactly once per analysis with references to later declarations allowed. Re-entering an evaluating binding is a cycle. Names exclude the textual dollar prefix. NOW is reserved and resolves to a non-null timestamp built-in. Top-level bindings have no implicit current row.

#### Scenario: Forward dependency

- **WHEN** start references end declared later and end references NOW
- **THEN** start refers to the declaration slot for end and end refers to the built-in

#### Scenario: Unused cycle

- **WHEN** A depends on a subquery using B and B references A
- **THEN** analysis reports cyclic_binding even when the main query references neither

#### Scenario: Unknown name

- **WHEN** a binding refers to an undeclared variable
- **THEN** undefined_variable identifies that name and the enclosing binding

#### Scenario: Duplicate or reserved name

- **WHEN** a declaration repeats another name or declares NOW
- **THEN** duplicate_binding or reserved_binding identifies the name

### Requirement: Malformed input and diagnostics

Analysis SHALL reject missing recursive targets, cyclic expression or subquery graphs and invalid field or operation identifiers with invalid_node. Semantic failures SHALL distinguish binding errors, field resolution, unknown constants, arity, type mismatch, unrelated collections, chain shape and direction, missing lower scope, main and nested predicates, ordering and aggregates. Errors identify the applicable operation, offending name or enclosing binding and describe type mismatches.

#### Scenario: Missing target

- **WHEN** a field access lacks its source or a nested query pointer is empty
- **THEN** analysis reports invalid_node without dereferencing it

#### Scenario: Recursive graph

- **WHEN** a subquery contains itself inside its predicate
- **THEN** analysis terminates with invalid_node

#### Scenario: Wrong operand

- **WHEN** a binding adds text to an integer
- **THEN** type_mismatch identifies addition, the binding and the expected numeric and received text types

### Requirement: Symbol resolution and event dependence

Analysis SHALL resolve severity names to typed constants and compare identifiers without ASCII case distinctions. External parameters, LET and NOW share one namespace. Reject conflicts and retain original diagnostic spelling. NOW remains symbolic. A field or query depends on events. Operations and chains inherit dependence from any operand and references inherit it transitively from resolved bindings. Scalar reduction of event data retains dependence.

#### Scenario: Independent calculation

- **WHEN** a binding uses a later binding based on NOW and a duration
- **THEN** its timestamp can establish scope

#### Scenario: Hidden query

- **WHEN** a timestamp binding uses the minimum of a bound event time collection through an alias
- **THEN** it remains event-dependent

#### Scenario: Unknown constant

- **WHEN** a named constant is FOREVER or otherwise unknown
- **THEN** unknown_constant identifies the name

#### Scenario: Reserved names

- **WHEN** an external parameter or binding declares Now
- **THEN** analysis rejects the conflict with NOW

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

### Requirement: Additional search predicate

Analysis SHALL resolve an optional navigation predicate with the primary bindings and event schema, requiring a scalar Boolean. Its time comparisons SHALL NOT contribute to the primary scope. Only the analyzer SHALL construct the search pair. Expose the primary program independently for surrounding events.

#### Scenario: Find a later error

- **WHEN** a bounded program is analyzed with a severity predicate referencing a declared threshold
- **THEN** the search uses the same slots and requires no additional lower bound

#### Scenario: Invalid search

- **WHEN** the search returns a collection
- **THEN** semantic analysis rejects it before generation

#### Scenario: Local identities

- **WHEN** two independently analyzed searches assign the same source number
- **THEN** each search retains its own primary program and navigation sources
