## ADDED Requirements

### Requirement: Independent viewer ranges

A logical query SHALL share immutable inputs and origin across two independent page operations. Keep historical IDs in retrieval order and arrivals in increasing order. Distinguish provisional and committed extents, unrequested history and known adjacency without inferring matches from ID differences.

#### Scenario: Concurrent delivery

- **WHEN** one range blocks or is cancelled after the origin arrives
- **THEN** the other can finish and retain its own status, position and allowance

#### Scenario: Gap resolution

- **WHEN** arrivals precede ascending historical exhaustion
- **THEN** show distinct ranges until exhaustion, while descending history adjoins arrivals at the newer edge

#### Scenario: Interrupted pages

- **WHEN** both streams reconnect to a continuous history
- **THEN** resume each accepted prefix independently, replay unconfirmed finishes and acknowledge U only on successful exhaustion including empty intervals

### Requirement: Ordered viewport retrieval

Only the latest viewport of a live query SHALL update the view. Assemble complete ordered results from hits and deduplicated misses. Split only explicit request size errors and terminate at one ID.

#### Scenario: Reordered responses

- **WHEN** a newer viewport completes before an older one
- **THEN** the older completion is obsolete and cannot evict newer data

#### Scenario: Mixed lookup

- **WHEN** duplicates, misses and retained events occur together
- **THEN** preserve every position, issue no call for a full hit and propagate admission failures without subdivision

### Requirement: Shared bounded bodies

Tabs SHALL share an entry and byte bounded cache of immutable events per established database history, separate from IDs and binary attachments.

#### Scenario: Retention and eviction

- **WHEN** a row expires or a large body bypasses the cache
- **THEN** existing references remain valid, uncached lookups can miss and the cache retains no permanent negative entry

#### Scenario: Continuity lost

- **WHEN** identity changes, the watermark rewinds or a restore is known
- **THEN** invalidate old cache and selection generations and reject stale completions

### Requirement: Commit and refresh scheduling

The publisher SHALL wake the loop directly with bounded coalescing and no periodic sampling. The interactive viewer SHALL coalesce changes per logical query through the latest observed committed watermark. The first pending advance starts a one-shot delay. Successive automatic incremental starts SHALL be separated by at least the configured interval, defaulting to 500 ms. Server publication, native RPC sessions and Python clients SHALL remain independent of viewer timing.

#### Scenario: Commit burst

- **WHEN** commits race wakeup consumption or a blocked observer
- **THEN** the latest committed state remains observable without waiting for delivery on the writer

#### Scenario: Viewer pacing

- **WHEN** more changes arrive during a pending interval
- **THEN** preserve U, allow only one active increment and retain subsequent demand without an idle timer or delaying explicit refresh

#### Scenario: Sustained notifications

- **WHEN** further advances arrive before the first deadline or during a refresh, including before its first response
- **THEN** keep the first deadline fixed and allow the next automatic start no earlier than one interval after the actual previous automatic start, even if that start was late

#### Scenario: Interactive work and idle periods

- **WHEN** an automatic refresh is deferred
- **THEN** manual refresh, initial execution, history, explicit continuation, viewport and inspection reads, attachment ranges, validation and search bypass the delay
- **AND** after exhaustion covers all observations there is no pending timer
