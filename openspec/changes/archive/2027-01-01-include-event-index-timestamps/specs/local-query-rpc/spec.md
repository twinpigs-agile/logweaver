## MODIFIED Requirements

### Requirement: Page completion

The service SHALL await an ordinary finish after all prior pushes on the same receiver. Handlers SHALL accept paired ingestion IDs and UTC nanoseconds into owned storage before acknowledgment. The caller SHALL advance an incremental watermark only on successful exhaustion of the fixed interval.

#### Scenario: Empty interval

- **WHEN** no row in the interval matches
- **THEN** finish carries start metadata, the upper bound, empty entries and exhausted

#### Scenario: Error after delivery

- **WHEN** a push rejects or execution fails after an accepted prefix
- **THEN** query rejects or returns an error and the prefix cannot commit a successful page

#### Scenario: Further arrivals

- **WHEN** a partially delivered increment resumes after a new arrival beyond its upper bound
- **THEN** it retains the original upper bound and excludes that arrival

#### Scenario: Protocol boundary

- **WHEN** a peer uses the earlier ID-only reader contract
- **THEN** reject the incompatible call before an omitted timestamp can appear as a valid zero

#### Scenario: Delivery capacity

- **WHEN** native chunks and physical blocks differ in size
- **THEN** preserve each pair through assembly and fences and charge 16 bytes per entry for native, pending and outstanding payloads before admission

### Requirement: Independent viewer ranges

A logical query SHALL share immutable inputs and origin across two independent page operations. Store one contiguous index of ID and original UTC pairs per range. Keep history in retrieval order and arrivals in increasing ingestion ID order. Distinguish provisional and committed extents, unrequested history and known adjacency without inferring matches from ID differences.

#### Scenario: Concurrent delivery

- **WHEN** one range blocks or is cancelled after the origin arrives
- **THEN** the other can finish and retain its own status, position and allowance

#### Scenario: Gap resolution

- **WHEN** arrivals precede ascending historical exhaustion
- **THEN** show distinct ranges until exhaustion, while descending history adjoins arrivals at the newer edge

#### Scenario: Interrupted pages

- **WHEN** both streams reconnect to a continuous history
- **THEN** resume each accepted prefix independently, replay unconfirmed finishes and acknowledge U only on successful exhaustion including empty intervals

#### Scenario: Retention after delivery

- **WHEN** a selected body expires before it is fetched
- **THEN** its original time remains available in the index and lookup by database and ingestion ID can report a missing event
