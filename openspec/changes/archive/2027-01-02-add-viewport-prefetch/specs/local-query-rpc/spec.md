## ADDED Requirements

### Requirement: Concurrent viewport controller

The native adapter SHALL aggregate independently complete event calls into a partially ready viewport. It SHALL deduplicate pending demand per tab, bound work and accept only current identities from the established history and query.

#### Scenario: Overlapping tabs

- **WHEN** tabs share an identical pending batch and one closes
- **THEN** preserve the other consumer and deliver immutable shared references without copying event data

#### Scenario: Stale response

- **WHEN** a query, connection, database history or visible range changes during a request
- **THEN** discard incompatible work and never overwrite current presentation with obsolete results

#### Scenario: Aggregate size refusal

- **WHEN** a multi-position request receives an explicit request size limit
- **THEN** subdivide only refused demand down to single positions, treating admission, single oversize, database and connection failures as terminal until explicit retry or changed demand
