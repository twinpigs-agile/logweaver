## ADDED Requirements

### Requirement: Optional in-process query service

A capable daemon SHALL run explicitly enabled native query RPC in the same process as collection. It SHALL listen only on literal 127.0.0.1 with an OS-assigned port reported through daemon diagnostics. Publish initial committed state and subsequent watermarks after successful commits. RPC admission and client progress MUST NOT gate collection or readiness.

#### Scenario: End-to-end delivery

- **WHEN** an application record is committed while a viewer subscribes
- **THEN** that viewer can obtain its ID incrementally, fetch the event and read attachment ranges

#### Scenario: Degraded service

- **WHEN** an RPC listener fails or a client suspends callbacks
- **THEN** independent collection continues and service failures are diagnosed

#### Scenario: Writer lifecycle

- **WHEN** the database disconnects or shutdown begins
- **THEN** retire the reader generation, cancel work and release connections without waiting for client acknowledgments

#### Scenario: Transaction failure

- **WHEN** the database rolls back a failed write
- **THEN** the published state remains at the previous committed watermark
