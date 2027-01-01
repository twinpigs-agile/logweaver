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

A pass SHALL advance each in-memory cursor to the validated tail only after a successful atomic store. Processed records include duplicates and discarded incoming identity collisions. These SHALL allow other rings and future passes to proceed. A database exception stops the pass. Earlier successful ring commits stand. Restart or retry must permit an uncertain commit to be recognized without duplicating events.

#### Scenario: Second ring fails

- **WHEN** the first store succeeds and the second fails
- **THEN** the third ring is not attempted and the second retains its previous cursor

#### Scenario: Discarded tail

- **WHEN** a committed snapshot ends with a conflicting event
- **THEN** the next ring is processed and the next pass starts beyond the conflict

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

- **WHEN** a surviving database event contradicts its durable checkpoint CRC
- **THEN** synchronization fails even if the live tail equals the committed counter

### Requirement: Unresolved collisions

On every connection the collector SHALL compare live identities through the durable floor with surviving rows and exact checkpoint CRCs across rings. It SHALL retain that evidence in memory through an uninterrupted first pass. Incoming conflicts preserve history and allow collection. Contradictory durable CRCs SHALL stop synchronization, attempt floor reconciliation and report the discrepancy without evicting records.

#### Scenario: Rollback hides a conflict

- **WHEN** an older record conflicts below an absent or matching live checkpoint
- **THEN** reconciliation detects it and continues on both the initial and subsequent starts even after the global counter advances

#### Scenario: Another pass after collision

- **WHEN** valid events follow a collision
- **THEN** collection persists them without requiring a restart

#### Scenario: Inconsistent checkpoints

- **WHEN** two durable checkpoints disagree about the CRC of the same identity
- **THEN** synchronization fails even without a surviving event

#### Scenario: Expired identity during an uninterrupted pass

- **WHEN** A advances from 1 to 2 after expiration and B presents a conflicting 1 in the same initial pass
- **THEN** the remembered CRC protects 1 and B can advance without recreating the expired row

#### Scenario: Reconstruction after the last durable CRC disappears

- **WHEN** A commits 2, B fails before committing 1 and the collector is rebuilt without a row or exact checkpoint for 1
- **THEN** B's 1 may be accepted as new if above B's checkpoint and no surviving history is overwritten

### Requirement: Bounded collision reporting

The collector SHALL aggregate incoming collisions with bounded state, indicating phase, UUID, ring, count, representative counter, persisted and incoming CRCs and action. It SHALL report persistence outcomes only after commit, avoid repeated reports for the same immediate retry and use non-evicting SYSTEM diagnostics with fallback. Reporting failure SHALL leave successful reconciliation and collection intact.

#### Scenario: Many conflicts in the diagnostic ring

- **WHEN** many SYSTEM identities conflict and no diagnostic fits
- **THEN** a bounded fallback report preserves live records and collection continues without recursive reporting

#### Scenario: Transaction failure

- **WHEN** a transaction fails after detecting an incoming collision
- **THEN** no successful discard report or cursor progress is published

### Requirement: Collector diagnostic boundaries

Rollback, collision and consistency reports SHALL attempt non-evicting SYSTEM insertion. Secondary reporting SHALL follow storage release and completion of any related transaction. It SHALL preserve durable results, cursor progress, collision aggregation and immediate retry suppression. The collector SHALL attempt a direct operator notice for a consistency failure even when locally recorded.

#### Scenario: Full diagnostic ring after commit

- **WHEN** a committed collision report cannot fit
- **THEN** the collector attempts one secondary aggregate after release and continues without repeating it for the same immediate retry

#### Scenario: Unavailable reconciliation report

- **WHEN** an advanced counter floor cannot be reported to either destination
- **THEN** the floor stays advanced and reconciliation retains its original result

### Requirement: Database-local collection order

Collection SHALL preserve source identity, event time, collision decisions and per-ring progress independently of database ingestion identifiers. Every newly inserted event SHALL receive a distinct increasing identifier in commit order and within each snapshot in iteration order. The collector SHALL leave allocation to the database outside storage ownership.

#### Scenario: Interleaved sources

- **WHEN** an older event from another storage or ring is collected after a newer event
- **THEN** the later insertion has a higher ingestion identifier regardless of its counter or UTC

#### Scenario: Independent databases

- **WHEN** two databases ingest identical original events in different orders
- **THEN** the stored identities and CRCs agree while ingestion identifiers follow insertion order within each database

#### Scenario: Uncertain commit

- **WHEN** a successful commit loses its acknowledgement and collection retries
- **THEN** committed rows keep their identifiers and only additional rows can advance the watermark

### Requirement: Original source clock

Collection SHALL preserve source offset through snapshots and persistence without substitution at collection time.

#### Scenario: Different hosts

- **WHEN** a collector in UTC receives a record from UTC+05:45
- **THEN** the row stores 345
