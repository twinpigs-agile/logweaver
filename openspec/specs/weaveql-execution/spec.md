# WeaveQL query execution Specification

## Purpose

Define [local event retrieval](../../../docs/weaveql-query-execution.md) under [ADR 0013](../../../docs/adr/0013-pull-based-weaveql-execution.md).

## Requirements

### Requirement: Pull and ownership

A database-independent C++ executor SHALL accept analyzed programs and searches and return one independently owned chunk per call. Return source identity, event metadata, text, attachment format and size and separate ingestion ID. Caller-owned continuations SHALL preserve the original clock, horizon, page allowance and applicable positions.

#### Scenario: Independent lifetime

- **WHEN** a statement is finalized, its row expires and the executor is destroyed
- **THEN** the returned event still owns its data including embedded zero bytes

### Requirement: Chunk boundaries

Use positive logical page size, count and byte limits. Account for fixed event objects and owned text bytes excluding attachment content. The executor SHALL return an oversized first event intact and alone. Look ahead by at most one matching row and advance only through delivered matches.

#### Scenario: Page spans chunks

- **WHEN** three matches fit a logical page but only two fit a chunk
- **THEN** the continuation retains one remaining position and starts strictly after the second returned ID

#### Scenario: Byte boundary

- **WHEN** the second event would exceed the byte target
- **THEN** return only the first event and leave the second eligible for the following chunk

### Requirement: Independent history and increments

Capture H and T initially. History SHALL resume strictly around P in either direction through H. Each new increment captures U and selects (L,U] ascending, resuming after C through the same U across pages. Nested history remains visible through the applicable horizon. Distinguish more in page, more pages and exhaustion. Only exhaustion allows acknowledgment through U.

#### Scenario: Late arrival

- **WHEN** an event arrives while a previous interval is incomplete
- **THEN** the next interval may select it using the original NOW and the historical position remains unchanged

#### Scenario: Empty interval

- **WHEN** no candidate qualifies
- **THEN** the caller can advance to U even if no events were delivered

### Requirement: Individual events and byte ranges

Lookup SHALL use the database-local positive ingestion ID. Missing rows return not found. Only separate range requests return content with total size and zero-based offset. Limit the range by request, configured maximum and available suffix.

#### Scenario: Empty suffix

- **WHEN** the requested length is zero or the valid offset is exactly the total size
- **THEN** return empty owned bytes and valid metadata

#### Scenario: Beyond the end

- **WHEN** the offset exceeds the attachment size
- **THEN** report an invalid range

### Requirement: SQLite read lifetime

Use an independent read-only connection with current schema validation. Every request SHALL release statements and its read transaction before returning or reporting an error. Sample the applicable watermark within the same transaction as the query. Report structured errors without partial successful results.

#### Scenario: Reader release

- **WHEN** a caller retains a chunk after successful retrieval or evaluation fails
- **THEN** the reader is in autocommit with no active transaction or statement

#### Scenario: Incompatible database

- **WHEN** the database is missing or incompatible
- **THEN** opening fails without initializing or converting it
