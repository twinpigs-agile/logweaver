## MODIFIED Requirements

### Requirement: Collection and outage scheduling

On connection the application thread SHALL collect immediately, run retention maintenance after successful collection and wait the configured interval between passes. A transient database failure, including initial open, SHALL cause disconnect, interval wait, reopen and checkpoint restore. Attempt one outage report per episode and one recovery report after a successful cycle. Durable contradictions stop synchronization. Incoming collisions permit normal operation.

#### Scenario: Database initially inaccessible

- **WHEN** storage and settings are healthy but SQLite cannot open
- **THEN** the daemon can become ready and retries after the interval

#### Scenario: Repeated outage

- **WHEN** several attempts fail before a complete successful cycle
- **THEN** one unavailable and one recovered report are attempted

#### Scenario: Fatal consistency error

- **WHEN** a database event contradicts a durable checkpoint during startup
- **THEN** startup fails without an outage retry loop

#### Scenario: Reused incoming identity

- **WHEN** reconciliation or a collection pass detects a live event conflicting with durable history
- **THEN** the daemon stays operational, performs maintenance and collects subsequent events without disconnecting or announcing an outage
