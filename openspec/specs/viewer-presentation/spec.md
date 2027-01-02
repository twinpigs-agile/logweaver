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

### Requirement: Local viewport ownership

Each tab SHALL retain immutable body references under separate count and byte limits, prefer visible rows and evict by logical row distance. Painting SHALL only inspect bounded local state without initiating retrieval, waiting for RPC or rebuilding the presentation.

#### Scenario: Partially ready view

- **WHEN** some bodies are available while others are unrequested, loading, missing or failed
- **THEN** expose each state locally with the original key and report changed identities for targeted redraw

#### Scenario: Visible pressure

- **WHEN** simultaneous large events exceed normal and additional bounded visible capacity
- **THEN** keep admitted bodies, expose pressure for the remainder and avoid automatic refetch loops

#### Scenario: Chronological insertion

- **WHEN** an anchor moves after backfill or late arrivals
- **THEN** reuse matching identities, recompute proximity around the restored range and fetch only relevant misses

### Requirement: Bounded viewport demand

Updates SHALL coalesce demand and prioritize visible over adjacent and speculative rows, bounding queued and active work independently of total index size.

#### Scenario: Rapid reversal

- **WHEN** the user reverses scrolling and then stops
- **THEN** bias demand toward motion, rebalance on explicit stop, retain useful overlap and discard obsolete demand without periodic wakeups

#### Scenario: Inactive tab

- **WHEN** the owner suspends a tab and trims local ownership
- **THEN** stop its speculative activity while preserving the lightweight index and independent inspection snapshots

### Requirement: Affordable visible recovery

The owner SHALL reconsider previously pressure-refused visible rows against current count and byte budgets, prefer visible demand and reuse compatible ownership before new retrieval.

#### Scenario: Window shrinks to previously refused rows

- **WHEN** 100 visible bodies with 384 KiB messages fill both standard budgets and the viewport shrinks to the last 16 refused rows
- **THEN** recover all 16 automatically while respecting the ordinary and additional limits

#### Scenario: Stable refusals

- **WHEN** unchanged demand is submitted repeatedly or inspected locally
- **THEN** avoid repeated requests for unaffordable bodies and leave unrelated terminal outcomes closed

### Requirement: Explicit preview and navigation settling

Preview SHALL expose current keys and available immutable bodies without issuing new requests. Rapid motion SHALL replace one monotonic deadline with a configurable delay of 100 ms by default.

#### Scenario: Held drag

- **WHEN** dragging pauses across several loop turns
- **THEN** remain in preview until release, then immediately admit only the latest demand with normal prefetch

#### Scenario: Index changes during rapid motion

- **WHEN** rapid movement resets the deadline and historical or incremental materialization repositions the anchor
- **THEN** preserve suppression and the last movement deadline, allowing explicit completion or settlement at the deadline

#### Scenario: Ordinary navigation

- **WHEN** displaying initial results, scrolling normally, following the tail or jumping explicitly
- **THEN** admit visible misses immediately and suppress neighborhood demand for jump only
