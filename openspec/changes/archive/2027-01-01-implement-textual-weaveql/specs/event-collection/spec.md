## ADDED Requirements

### Requirement: Original source clock

Collection SHALL preserve source offset through snapshots and persistence without substitution at collection time.

#### Scenario: Different hosts

- **WHEN** a collector in UTC receives a record from UTC+05:45
- **THEN** the row stores 345
