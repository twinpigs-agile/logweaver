## ADDED Requirements

### Requirement: Additional search predicate

Analysis SHALL resolve an optional navigation predicate with the primary bindings and event schema, requiring a scalar Boolean. Its time comparisons SHALL NOT contribute to the primary scope.

#### Scenario: Find a later error

- **WHEN** a bounded program is analyzed with a severity predicate referencing a declared threshold
- **THEN** the search uses the same slots and requires no additional lower bound

#### Scenario: Invalid search

- **WHEN** the search returns a collection
- **THEN** semantic analysis rejects it before generation
