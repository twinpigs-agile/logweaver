## ADDED Requirements

### Requirement: Event-driven RPC lifecycle

The host SHALL wake on database availability, replacement, disconnect, listener failure and stop without steady periodic lifecycle checks. Only actual failures need retry delays.

#### Scenario: Idle generation

- **WHEN** the active database and listener remain unchanged
- **THEN** no recurring lifecycle timer is scheduled and shutdown can wake the service directly

#### Scenario: Replacement

- **WHEN** a writer generation changes during service or recovery
- **THEN** retire old connections and use the latest published generation without waiting on the writer
