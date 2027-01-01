## ADDED Requirements

### Requirement: Loopback opt-in

The daemon SHALL default to RPC disabled. Accept only 0 or 1 for enabled under [rpc]. The service requires explicit build support and enabled=1. Unsupported builds SHALL diagnose a requested service and continue collection.

#### Scenario: Defaults

- **WHEN** the RPC section is absent
- **THEN** no query listener starts

#### Scenario: Unsupported address

- **WHEN** the configuration supplies a bind address
- **THEN** ordinary unknown setting validation rejects it

#### Scenario: Feature absent from the build

- **WHEN** enabled=1 is requested from a daemon built without RPC
- **THEN** a diagnostic reports the unavailable service and collection can still persist events
