# Spec Delta

## ADDED Requirements

### Requirement: External diagnostics after release

Storage ownership SHALL end before any external diagnostic output or callback on every exit, including constructor failure. Only local insertion and independent capture of report data are permitted during ownership. No delivery failure SHALL affect release or transfer of the recovery obligation.

#### Scenario: Blocked destination

- **WHEN** a secondary report is waiting for the destination
- **THEN** an independent participant can acquire the same storage and write

#### Scenario: Failed access construction

- **WHEN** required repair throws while acquiring access
- **THEN** the guard releases with recovery pending before the failure report is delivered
