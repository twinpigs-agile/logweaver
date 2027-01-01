## ADDED Requirements

### Requirement: Local calendar lowering

SQLite SHALL use integer day numbers and wall-clock nanoseconds. Resolve constant local dates to indexed UTC bounds when exact, considering transitions independently for both edges. Preserve exact semantics for skipped or discontinuous dates and the signed nanosecond limits. Use the instant's actual offset for recurring comparisons.

#### Scenario: Transition day

- **WHEN** a query selects 29 March 2026 in Europe/Belgrade
- **THEN** it covers 23 hours from 28 March 23:00 UTC until 29 March 22:00 UTC exclusive

#### Scenario: Repeated hour

- **WHEN** both occurrences of 02:30 on 25 October 2026 in Belgrade are present
- **THEN** both match the same recurring time of day

#### Scenario: Before the epoch

- **WHEN** the UTC timestamp is minus one nanosecond
- **THEN** it belongs to the last nanosecond of 31 December 1969

#### Scenario: Discontinuous day

- **WHEN** a rollback crosses into the preceding date after midnight
- **THEN** calendar selection preserves both parts of the requested date and excludes the intervening instants

#### Scenario: Skipped date

- **WHEN** zone data advances past a whole day
- **THEN** date equality selects no events and neither neighboring date loses its boundary event
