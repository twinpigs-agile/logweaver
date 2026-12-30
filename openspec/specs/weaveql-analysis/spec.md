# WeaveQL semantic analysis Specification

## Purpose

Resolve a complete [program](../weaveql-ir/spec.md) to independent typed expressions. This pass validates structure and types without folding constants, evaluating variables or executing a query.

## Requirements

### Requirement: Independent typed output

Successful analysis SHALL leave the input unchanged and retain resolved nodes, recursive result types, declaration order, source identities and query clauses independently of input lifetime. Variable references use declaration slots, fields use schema slots and standalone output references use projection slots. Built-ins remain distinct. The original IR carries no inferred types.

#### Scenario: Mutated nested query

- **WHEN** after analysis the original nested projections are cleared and their owner destroyed
- **THEN** the resolved schema, aliases, typed operands and references remain usable

#### Scenario: No evaluation

- **WHEN** an integer division has a literal zero divisor
- **THEN** analysis preserves both operands and infers a real result without attempting division

### Requirement: Binding scope and dependencies

All binding names SHALL be registered before resolution. Every binding, even unused, must resolve exactly once per analysis with references to later declarations allowed. Re-entering an evaluating binding is a cycle. Names exclude the textual dollar prefix. NOW is reserved and resolves to a non-null integer built-in. Top-level bindings have no implicit current row.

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
- **THEN** duplicate_binding prevents a result

### Requirement: Malformed input and diagnostics

Analysis SHALL reject missing recursive targets, cyclic expression or subquery graphs and invalid field or operation identifiers with invalid_node. Semantic failures SHALL distinguish binding errors, field resolution, duplicate outputs, arity, type mismatch, unrelated collections, invalid source, predicate, grouping, ordering and aggregate contexts. Errors identify the applicable operation, offending name or enclosing binding and describe type mismatches.

#### Scenario: Missing target

- **WHEN** a field access lacks its source or a nested query pointer is empty
- **THEN** analysis reports invalid_node without dereferencing it

#### Scenario: Recursive graph

- **WHEN** a subquery contains itself as its source
- **THEN** analysis terminates with invalid_node

#### Scenario: Wrong operand

- **WHEN** a binding adds text to an integer
- **THEN** type_mismatch identifies addition, the binding and the expected numeric and received text types
