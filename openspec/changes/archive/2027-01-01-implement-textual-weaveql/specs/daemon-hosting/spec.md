## ADDED Requirements

### Requirement: Offset maintenance

The application thread SHALL sample the system zone independently of process overrides outside the storage mutex at startup and approximately every minute. Maintain at least 24 hours ahead normally. Locate detected transitions to one second. Publish under existing storage ownership and reuse valid discovery work.

#### Scenario: Manual change

- **WHEN** the active offset changes by thirty minutes
- **THEN** the next successful maintenance check replaces stale coverage without changing prior records
