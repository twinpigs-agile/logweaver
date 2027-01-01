## MODIFIED Requirements

### Requirement: Pull and ownership

A database-independent C++ executor SHALL accept analyzed programs and searches and return one independently owned chunk per call. Return only contiguous eight-byte database-local ingestion IDs. Retrieve source identity, metadata, text and attachment format and size separately through get_events. Caller-owned continuations SHALL preserve the original clock, horizon, page allowance and applicable positions.

#### Scenario: Independent lifetime

- **WHEN** a statement is finalized, its row expires and the executor is destroyed
- **THEN** selected IDs and independently retrieved events retain their data including embedded zero bytes

### Requirement: Chunk boundaries

Selection SHALL limit matches by positive logical page and identifier counts, looking ahead by at most one match. Event retrieval SHALL bound input positions and owned event bytes independently. Charge distinct fixed event objects plus their owned text excluding attachment content. Permit an oversized event only in a single-position request.

#### Scenario: Page spans chunks

- **WHEN** three matches fit a logical page but only two fit a chunk
- **THEN** the continuation retains one remaining position and starts strictly after the second returned ID

#### Scenario: Byte boundary

- **WHEN** the second event would exceed the byte target
- **THEN** reject the whole request with a structured error advising a smaller list

### Requirement: Individual events and byte ranges

Attachment lookup SHALL use the database-local positive ingestion ID. Missing attachments due to deleted events return not found. Only separate range requests return content with total size and zero-based offset. Limit the range by request, configured maximum and available suffix.

#### Scenario: Empty suffix

- **WHEN** the requested length is zero or the valid offset is exactly the total size
- **THEN** return empty owned bytes and valid metadata

#### Scenario: Beyond the end

- **WHEN** the offset exceeds the attachment size
- **THEN** report an invalid range

### Requirement: Delivery of source minutes

Ordered retrieval of one or many events SHALL deliver the nullable offset alongside absolute time, without an extra stored timestamp.

#### Scenario: Unknown offset

- **WHEN** an event has no source offset
- **THEN** delivery preserves the absolute instant and leaves the offset absent

## ADDED Requirements

### Requirement: Ordered event retrieval

get_events SHALL return a complete owned response with one result per supplied positive signed 64-bit identifier, preserving order, duplicates and explicit missing positions. SQLite SHALL use bounded parameterized indexed groups within its runtime limits. Empty input succeeds without SQL. Use one read snapshot across groups. Release it before returning. No partial success or event continuation is permitted.

#### Scenario: Retention and duplicates

- **WHEN** a request for 3, 100, 3, 1 follows removal of 100
- **THEN** the second position is missing and both occurrences of 3 remain without changing selection state

#### Scenario: Position limit

- **WHEN** the input exceeds the configured position limit even counting missing and duplicate IDs
- **THEN** reject it with a structured error advising a smaller list

#### Scenario: Variable limit

- **WHEN** a valid request contains more positions than available SQLite parameter slots
- **THEN** multiple bounded groups preserve the original order

#### Scenario: Invalid identifier

- **WHEN** a requested identifier is zero or negative
- **THEN** the operation reports invalid_request
