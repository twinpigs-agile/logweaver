## MODIFIED Requirements

### Requirement: Pull and ownership

A database-independent C++ executor SHALL accept analyzed programs and searches and return one independently owned chunk per call. Return only contiguous eight-byte database-local ingestion IDs. Retrieve source identity, metadata, text and attachment format and size separately through get_events. Caller-owned continuations SHALL preserve the original database UUID, clock, horizon, page allowance and applicable positions.

#### Scenario: Independent lifetime

- **WHEN** a statement is finalized, its row expires and the executor is destroyed
- **THEN** selected IDs and independently retrieved events retain their data including embedded zero bytes

## ADDED Requirements

### Requirement: Database-bound query origins

An executor SHALL expose the database UUID and committed ingestion watermark as one consistent state. Initial execution SHALL capture both from its read snapshot. History, retry, incremental and navigation requests SHALL reject a foreign database UUID with a structured database mismatch before interpreting event positions. Reuse of a valid origin preserves its identity, historical watermark, NOW, offset and parameter set across calls.

#### Scenario: Replacement at the same path

- **WHEN** a continuation from the old database reaches a reader on a newly created database even with an identical watermark
- **THEN** it fails with database mismatch and releases its transaction without returning identifiers

#### Scenario: Independent caller progress

- **WHEN** two callers resume on a reopened instance after inserts and retention
- **THEN** each retains its own coordinates and original database UUID, and only new incremental intervals sample the current upper bound
