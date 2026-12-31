## REMOVED Requirements

### Requirement: Ordered output

**Reason**: Every query returns complete events.
**Migration**: Apply field access to a selected event or event collection.

### Requirement: Group validity

**Reason**: The language no longer partitions an implicit query group.
**Migration**: Reduce explicit lists or event-derived collections.

### Requirement: Source and field scope

**Reason**: The former source and projection model allowed arbitrary result shapes.
**Migration**: Use the fixed event scope, Boolean predicates and nested sort keys.

### Requirement: Predicate scope

**Reason**: The former source and projection model allowed arbitrary result shapes.
**Migration**: Use the fixed event scope, Boolean predicates and nested sort keys.

### Requirement: Ordering resolution

**Reason**: The former source and projection model allowed arbitrary result shapes.
**Migration**: Use the fixed event scope, Boolean predicates and nested sort keys.

## ADDED Requirements

### Requirement: Current event scope

Every query SHALL select complete [events](../weaveql-types/spec.md) from the common history. Bare fields resolve by exact name or predefined field in a main or nested predicate or nested sort key. Each nested query has its own current event. A binding has no implicit event.

#### Scenario: No implicit correlation

- **WHEN** a nested query tests pid
- **THEN** it refers to its own event even inside another event predicate

#### Scenario: Explicit access

- **WHEN** a binding requests the PID field of FIRST of a bound query
- **THEN** it receives a nullable integer

### Requirement: Event predicates

The required main predicate and any nested predicate SHALL have scalar Boolean type, possibly nullable. An omitted nested predicate selects all events in the common scope. A local predicate can narrow that history only for its own query.

#### Scenario: Nested predicate

- **WHEN** a nested predicate tests existence of another subquery
- **THEN** its scalar Boolean is accepted

#### Scenario: Lifted predicate

- **WHEN** a predicate is a collection of Boolean results
- **THEN** analysis rejects it and identifies the query context

### Requirement: Nested ordering

Only nested queries SHALL support ordered comparable sort keys with independent directions and an optional logical count limit. Future execution uses database ingestion order by default and to break ties. The main result's delivery direction and page size are independent execution choices.

#### Scenario: Multiple keys

- **WHEN** a nested query sorts by descending time then ascending tag with a limit of ten
- **THEN** analysis preserves both keys, directions and limit

#### Scenario: Invalid sort

- **WHEN** a sort expression yields a list or collection
- **THEN** analysis reports invalid_ordering

### Requirement: Common event history

The program SHALL constrain every query to the intersection of all [extracted bounds](../weaveql-analysis/spec.md). Preserve strictness and all runtime expressions without endpoint arithmetic or evaluation. An absent upper bound leaves the interval open. A required bound evaluating to NULL or an empty intersection selects no events.

#### Scenario: Concurrent constraints

- **WHEN** two lower and two upper bounds depend on runtime values
- **THEN** analysis retains all four without assuming which is tightest

#### Scenario: Additional local time

- **WHEN** a nested predicate compares time against another timestamp
- **THEN** the local test remains in that predicate and leaves the shared interval unchanged
