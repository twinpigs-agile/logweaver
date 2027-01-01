## ADDED Requirements

### Requirement: Fixed-offset calendar lowering

SQLite SHALL use integer day numbers and wall-clock nanoseconds. Translate constant local days to half-open UTC ranges on the indexed event timestamp. Each day spans exactly 86,400 seconds. Bind the fixed numeric offset for recurring and dynamic component comparisons. Preserve exact results for negative timestamps, both signed nanosecond limits and thresholds outside that range.

#### Scenario: Local day

- **WHEN** the query selects 1 December 2026 with offset +120
- **THEN** the UTC range starts on 30 November at 22:00 inclusive and ends on 1 December at 22:00 exclusive

#### Scenario: Before the epoch

- **WHEN** the UTC timestamp is minus one nanosecond and the offset is zero
- **THEN** it belongs to the last nanosecond of 31 December 1969

#### Scenario: Extreme instants

- **WHEN** projecting an endpoint with an offset that would overflow signed nanoseconds
- **THEN** the local date and time retain full precision and out-of-range day thresholds preserve the mathematical comparison

## REMOVED Requirements

### Requirement: Local calendar lowering

**Reason**: ADR 0015 replaces regional rules and transition handling with fixed offsets.
**Migration**: Use Fixed-offset calendar lowering with caller-supplied signed minutes and a constant 86,400-second day.
