# Spec Delta

## ADDED Requirements

### Requirement: Standalone recovery fallback

The standalone daemon SHALL retain standard-error fallback for an unavailable recovery or collector SYSTEM report. It SHALL report failed repairs to standard error once per storage instance until successful recovery or validation resets suppression. Failed operations still propagate.

#### Scenario: No room in SYSTEM

- **WHEN** a daemon repair succeeds but the report would require eviction
- **THEN** the daemon reports externally and preserves the surviving events

#### Scenario: Repeated failure

- **WHEN** repeated repairs fail on one daemon storage instance without intervening success
- **THEN** only the first failure produces the recovery failure diagnostic
