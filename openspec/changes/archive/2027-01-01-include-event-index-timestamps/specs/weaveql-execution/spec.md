## MODIFIED Requirements

### Requirement: Pull and ownership

A database-independent C++ executor SHALL accept analyzed programs and searches and return one independently owned chunk per call. Return contiguous 16-byte entries pairing each database-local ingestion ID with the original signed 64-bit UTC nanoseconds. Retrieve source identity, metadata, text and attachment format and size separately through get_events. Caller-owned continuations SHALL preserve the original database UUID, clock, horizon, page allowance and applicable positions.

#### Scenario: Independent lifetime

- **WHEN** a statement is finalized, its row expires and the executor is destroyed
- **THEN** selected entries and independently retrieved events retain their data including embedded zero bytes

#### Scenario: Late timestamp across pages

- **WHEN** a page ends with ID 103 and the time of 104 is earlier
- **THEN** continuation from 103 can return 104 with its exact original time and a qualifying increment can predate all history
