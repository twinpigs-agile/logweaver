## MODIFIED Requirements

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
