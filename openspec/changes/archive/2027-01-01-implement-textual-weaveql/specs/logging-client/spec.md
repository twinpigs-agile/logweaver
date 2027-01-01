## ADDED Requirements

### Requirement: Source clock sampling

After initialization writers SHALL use only the published schedule and event UTC under existing ownership. No calendar calls, waits for freshness, allocation, extra locks, refresh or per-miss reports are permitted.

#### Scenario: Offset unavailable

- **WHEN** the schedule does not cover an event, even after long inactivity
- **THEN** the event is logged with offset -32768

#### Scenario: Successful first write

- **WHEN** explicit initialization or a lazy first valid call creates the shared client
- **THEN** initialization may prepare its first schedule before locking and later calls use only mapped metadata even after long inactivity
