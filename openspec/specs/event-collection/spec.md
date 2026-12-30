# Event collection Specification

## Purpose

Transfer validated unread events from one storage to a synchronous database. The collector borrows both dependencies. The host owns scheduling and retries after disconnection.

## Requirements

### Requirement: Independent checkpoints and ordering

The collector SHALL restore each ring from the checkpoint for its storage UUID and index, using zero if absent and no physical offset. A pass processes rings by ascending data capacity with index as tie breaker, skips empty snapshots and reuses a single copy buffer sized for the largest capacity. Database calls and snapshot validation SHALL run outside the storage mutex. A database must consume the borrowed snapshot within its call.

#### Scenario: Different capacities

- **WHEN** ring 2 is smaller than equally sized rings 0 and 1 and all have unread data
- **THEN** the store order is 2, 0, 1 regardless of global event order

#### Scenario: Concurrent overwrite

- **WHEN** the database locks and overwrites the original storage while processing the copy
- **THEN** it still reads the acquired records and later writes to that ring are outside this snapshot

#### Scenario: Restart

- **WHEN** a new collector opens a previously committed storage
- **THEN** only surviving counters above each individual checkpoint are offered

### Requirement: Immediate bounded recovery

For insufficient [snapshot coverage](../ring-snapshots/spec.md) the collector SHALL retry with the same committed counter and invalid offset. On corruption it SHALL discard the copy, immediately verify the current live storage under lock, repair if necessary and retry from a full copy once. Repeated failure propagates without committing an invalid prefix.

#### Scenario: Stale boundary

- **WHEN** a partial copy needs bytes before its start
- **THEN** one full acquisition replaces the partial attempt without treating the gap as corruption

#### Scenario: Damaged payload

- **WHEN** a captured record fails CRC
- **THEN** the collector verifies live bytes and can persist repaired survivors in the same pass

#### Scenario: Repeated damage

- **WHEN** the fresh copy also fails integrity checks
- **THEN** the collector stops retrying and retains the prior committed cursor

### Requirement: Commit before progress

A pass SHALL advance each in-memory cursor to the validated tail only after a successful atomic store. A database exception stops the pass. Earlier successful ring commits stand. Restart or retry must permit an uncertain commit to be recognized without duplicating events.

#### Scenario: Second ring fails

- **WHEN** the first store succeeds and the second fails
- **THEN** the third ring is not attempted and the second retains its previous cursor

#### Scenario: Lost acknowledgement

- **WHEN** a store commits but its caller sees failure
- **THEN** reloading the durable checkpoint permits collection to resume beyond that commit

### Requirement: Restart reconciliation

On connection the collector SHALL compare the global counter with the durable floor for the UUID across surviving events and all checkpoints. If invalid or behind, it verifies and repairs storage as needed and raises the floor under lock without decreasing a concurrent advance. It compares the stored checkpoint CRC with any surviving database row and live record at that counter. Missing or evicted checkpoint records alone are acceptable.

#### Scenario: Complete expiration

- **WHEN** the last checkpoint is 90, no event rows survive and storage reports 50
- **THEN** the synchronized counter is raised to at least 90 before normal collection resumes

#### Scenario: Checkpoint evicted

- **WHEN** the ring contains only newer records and the checkpoint row has expired
- **THEN** unread records can still be collected

#### Scenario: Conflicting checkpoint

- **WHEN** a surviving checkpoint event has a different CRC
- **THEN** synchronization fails even if the live tail equals the committed counter

### Requirement: Unresolved collisions

During reconciliation the collector SHALL compare available persisted CRCs for unread identities below or at the floor and extend the check through older surviving history on rollback. A detected CRC conflict SHALL stop further passes, attempt floor reconciliation and attempt to report the ring, counter and expected and actual CRCs without evicting the conflicting record to log the error.

#### Scenario: Rollback hides a conflict

- **WHEN** an older live record conflicts with a surviving database row below an absent live checkpoint
- **THEN** the conflict stops synchronization instead of silently skipping the record

#### Scenario: Another pass after collision

- **WHEN** the same stopped collector is called again
- **THEN** it raises a consistency error before another store
