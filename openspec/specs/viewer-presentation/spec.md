# Viewer presentation

## Purpose

Describe the headless chronological presentation of materialized LogWeaver events independently of retrieval order.

## Requirements

### Requirement: Fixed chronological partition

Each selection SHALL use the signed pair (utc_ns, ingestion_id) and two contiguous vectors. Choose the key at count / 2 of the first distinct sorted nonempty batch. Store lesser keys descending and remaining keys ascending. Traverse the first in reverse and the second forwards. Only clear or reset discards the pivot.

#### Scenario: Equal times and a removed pivot

- **WHEN** a timestamp group spans both sides and the pivot event is removed
- **THEN** the stored key stays fixed and equal times still appear by increasing ingestion ID

#### Scenario: Row and key access

- **WHEN** a caller copies a bounded range across the pivot or searches a key in an empty or one-sided index
- **THEN** use constant-time row access and logarithmic bounds, exact lookup and strict neighbors in logical order without flattening the index

### Requirement: Atomic batch mutation

Insertion SHALL accept unordered entries with positive immutable IDs, suppress exact replays, reserve both sides before logical mutation and merge only affected suffixes. Removal SHALL compact each affected side once and retain capacity. No body eviction implies removal.

#### Scenario: Failure on the second partition

- **WHEN** capacity or allocation fails while preparing both sides
- **THEN** preserve membership, order and the previous pivot even if capacity grew

#### Scenario: Arbitrarily late delivery

- **WHEN** a page contains current events, exact repeats and events predating the earliest materialized time
- **THEN** place each distinct key once at its chronological position without a lateness cutoff

#### Scenario: Reuse and release

- **WHEN** the owner clears a selection or resets it for another history
- **THEN** discard the pivot and invalidate existing anchors, keeping capacity on clear and releasing it on reset

#### Scenario: Confirmed retention loss

- **WHEN** a caller removes repeated, absent and known missing keys in a batch
- **THEN** remove each matching materialized row once, leaving unrelated rows in order regardless of ID gaps

### Requirement: Committed integration and anchors

Presentation SHALL consume committed entries from either retrieval range without changing retrieval order or inferring completeness. Preserve the anchor's vertical pixel offset and look up its complete key only within the same established history and selection. Follow Tail SHALL target the newest chronological edge.

#### Scenario: Interrupted materialization

- **WHEN** a provisional prefix is interrupted while the other range commits
- **THEN** only committed entries contribute and a successful retry can add the interrupted page once

#### Scenario: Removal and replacement

- **WHEN** the anchor disappears
- **THEN** use its first surviving successor, otherwise its predecessor, with no restoration on an empty index or invalidated history

#### Scenario: Browsing during arrivals

- **WHEN** a later history page and new arrivals insert rows around a visible anchor
- **THEN** preserve its signed pixel offset at its new logical row and keep both retrieval cursors independent of presentation order

#### Scenario: Following the newest edge

- **WHEN** Follow Tail is active and an arrival predates the latest visible event
- **THEN** align the newest materialized chronological row at the bottom regardless of the ordinary anchor position
