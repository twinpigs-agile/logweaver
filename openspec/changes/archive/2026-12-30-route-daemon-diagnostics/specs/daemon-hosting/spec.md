# Spec Delta

## MODIFIED Requirements

### Requirement: Standalone recovery fallback

The daemon SHALL attempt ordinary diagnostics in SYSTEM first. For an unavailable report the daemon SHALL attempt delivery once to the mode-specific destination. For operator errors including database outages and consistency failures it SHALL attempt direct delivery once even if local insertion succeeds. A failed repair is reported once per storage instance until successful validation or recovery. Failed operations still propagate.

#### Scenario: No room in SYSTEM

- **WHEN** a daemon repair succeeds but the report would require eviction
- **THEN** the daemon reports externally and preserves the surviving events

#### Scenario: Repeated failure

- **WHEN** repeated repairs fail on one daemon storage instance without intervening success
- **THEN** only the first failure produces the recovery failure diagnostic

#### Scenario: Local success

- **WHEN** an ordinary diagnostic fits and is recorded
- **THEN** no secondary report is sent for that event

## ADDED Requirements

### Requirement: Mode-specific secondary delivery

The host SHALL select inherited stderr for foreground operation, local syslog for detached Linux and macOS, and Windows Event Log for detached Windows and service execution. Delivery SHALL be best effort without recursive reporting, retries or changes to storage outcomes, transactions, readiness, exit status or service status. The client SHALL remain local only.

#### Scenario: Detached shutdown

- **WHEN** standard streams have been redirected and a shutdown report cannot be recorded
- **THEN** the host still attempts its selected operating system destination before teardown

#### Scenario: Startup failure

- **WHEN** opening storage fails before readiness
- **THEN** the startup result remains failure even if the attempted diagnostic cannot be delivered

#### Scenario: Redirected foreground

- **WHEN** an operator redirects standard error
- **THEN** foreground secondary messages use that stream and command replies retain their established channels
