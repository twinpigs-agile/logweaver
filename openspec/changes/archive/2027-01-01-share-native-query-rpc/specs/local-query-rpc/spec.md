## ADDED Requirements

### Requirement: Shared native server

The optional server SHALL multiplex connections on KJ and dispatch bounded per-client work in fair turns to a shared pool of thread-confined SQLite readers. The independent writer SHALL be able to commit without waiting for delivery or query admission.

#### Scenario: Saturated readers

- **WHEN** two clients suspend delivery at the query limit
- **THEN** excess queries fail while commits and admitted independent work can progress

#### Scenario: Cancellation during SQL

- **WHEN** a client drops a query in active SQLite execution
- **THEN** the worker can interrupt it cooperatively and reuse the reader after releasing statements and the transaction

#### Scenario: Shutdown

- **WHEN** shutdown begins with queued jobs, callbacks and observations
- **THEN** admission stops, operations are cancelled and workers join without waiting for client acknowledgment

### Requirement: Resource lifetime

The server SHALL bound decoded inputs, connections, observers, jobs, queries, ordinary work and delivery bytes per connection and globally. Retain bulk response reservations through delivery. Allow a distinct single-event budget within protocol limits.

#### Scenario: Outstanding replies

- **WHEN** completed replies still occupy the available delivery budget
- **THEN** further bulk work returns a resource error until reservations are released

#### Scenario: Single large payload

- **WHEN** a single event exceeds the aggregate budget
- **THEN** deliver it completely within its own allowance or return a limit error without truncation

### Requirement: Committed publication

The publisher SHALL coalesce committed state across threads without a SQLite poll per observer. Observers SHALL receive an initial state and eventually the latest state while able to accept callbacks.

#### Scenario: Commit during registration

- **WHEN** state advances during registration or a pending callback
- **THEN** the latest state remains observable after acceptance without an unbounded queue

### Requirement: Native sessions and viewer ownership

Sessions SHALL support independent operations and reconnect. A bounded owning handoff SHALL permit provisional lookup. The viewer SHALL reject stale generations and retain the accepted prefix separately from committed pages.

#### Scenario: Interrupted page

- **WHEN** the same database resumes after partial acceptance
- **THEN** retry from the exclusive accepted position with remaining allowance, original clock and fixed bounds without advancing an unconfirmed watermark

#### Scenario: Lost continuity

- **WHEN** a tab closes, the UUID changes or a lower watermark is observed
- **THEN** stale callbacks cannot modify the replacement and invalid cache entries and coordinates are discarded

#### Scenario: Unconfirmed finish

- **WHEN** a final block is accepted but the page call does not succeed
- **THEN** retry from the last committed page boundary and preserve the previously confirmed incremental watermark
