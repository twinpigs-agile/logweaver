# Event retention Specification

## Purpose

Maintain bounded cleanup work after successful collection without changing the durable [checkpoint contract](../sqlite-persistence/spec.md).

## Requirements

### Requirement: Calendar expiration

Zero retention days SHALL disable automatic deletion. For positive N the UTC cutoff is midnight N calendar days before today, recomputed on UTC day change. Periods extending to the epoch or earlier expire no supported events. Each cleanup pass SHALL reconsider arrivals strictly older by event UTC, regardless of reception time. Checkpoints never expire.

#### Scenario: Boundary

- **WHEN** N is 7 on June 10 UTC
- **THEN** an event at June 3 midnight remains and one nanosecond earlier is eligible

#### Scenario: Late arrival

- **WHEN** a newly received event predates the cutoff after earlier cleanup finished
- **THEN** it is eligible that same day

#### Scenario: Disabled

- **WHEN** retention is zero
- **THEN** maintenance leaves even the oldest row intact

### Requirement: Bounded indexed cleanup

One maintenance transaction SHALL select at most 5000 oldest eligible identities by indexed UTC range, finish selection into reusable bounded storage and delete by primary key in the same transaction. An empty selection must avoid a full index or table scan and take no writer lock. Failure rolls back that batch. Freed pages are reusable without automatic full VACUUM.

#### Scenario: Sparse counters

- **WHEN** 5001 eligible records span different UUIDs with unrelated counters
- **THEN** the first successful transaction removes 5000 and leaves one eligible

#### Scenario: Idle database

- **WHEN** no timestamp is older than the cutoff
- **THEN** the indexed search finishes without reserving a writer slot

#### Scenario: Delete fails

- **WHEN** one selected key cannot be removed
- **THEN** earlier deletes in that batch roll back and preceding batches stay committed

### Requirement: Collection priority

The daemon SHALL perform maintenance only after a successful collection pass. Shutdown and the configured elapsed budget bound additional batches between transactions. An individual transaction may exceed the budget. The next cycle collects before resuming maintenance.

#### Scenario: Budget exhausted

- **WHEN** the first full batch takes longer than the budget
- **THEN** the next batch waits until another successful collection pass

#### Scenario: Maintenance outage

- **WHEN** cleanup fails after collection committed
- **THEN** normal outage handling applies without undoing the collection commit

### Requirement: Ingestion sequence through expiration

Retention SHALL continue selecting by event UTC. Cleanup and ordinary maintenance SHALL leave the persistent ingestion watermark, surviving ingestion identifiers and checkpoints unchanged.

#### Scenario: Partial expiration

- **WHEN** only some events from one insertion transaction precede the cutoff
- **THEN** only those events expire and surviving rows retain their identifiers even across gaps

#### Scenario: Entire history removed

- **WHEN** expiration removes the last surviving event
- **THEN** the next successful insertion uses the next identifier after the retained watermark
