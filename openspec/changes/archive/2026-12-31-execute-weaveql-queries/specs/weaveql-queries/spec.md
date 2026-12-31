## MODIFIED Requirements

### Requirement: Current event scope

Every query SHALL select complete logical [events](../../../../../specs/weaveql-types/spec.md) from the common history. Bare fields resolve by exact name or predefined field in a main or nested predicate or nested sort key. Each nested query has its own current event. A binding has no implicit event.

#### Scenario: No implicit correlation

- **WHEN** a nested query tests pid
- **THEN** it refers to its own event even inside another event predicate

#### Scenario: Explicit access

- **WHEN** a binding requests the PID field of FIRST of a bound query
- **THEN** it receives a nullable integer

### Requirement: Nested ordering

Only nested queries SHALL support ordered comparable sort keys with independent directions and an optional logical count limit. Execution uses database ingestion order by default and to break ties. The main result's delivery direction and page size are independent execution choices.

#### Scenario: Multiple keys

- **WHEN** a nested query sorts by descending time then ascending tag with a limit of ten
- **THEN** analysis preserves both keys, directions and limit

#### Scenario: Invalid sort

- **WHEN** a sort expression yields a list or collection
- **THEN** analysis reports invalid_ordering
