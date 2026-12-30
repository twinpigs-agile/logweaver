## MODIFIED Requirements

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

## ADDED Requirements

### Requirement: Bounded collision reporting

The collector SHALL aggregate incoming collisions with bounded state, indicating phase, UUID, ring, count, representative counter, persisted and incoming CRCs and action. It SHALL report persistence outcomes only after commit, avoid repeated reports for the same immediate retry and use non-evicting SYSTEM diagnostics with fallback. Reporting failure SHALL leave successful reconciliation and collection intact.

#### Scenario: Many conflicts in the diagnostic ring

- **WHEN** many SYSTEM identities conflict and no diagnostic fits
- **THEN** a bounded fallback report preserves live records and collection continues without recursive reporting

#### Scenario: Transaction failure

- **WHEN** a transaction fails after detecting an incoming collision
- **THEN** no successful discard report or cursor progress is published
