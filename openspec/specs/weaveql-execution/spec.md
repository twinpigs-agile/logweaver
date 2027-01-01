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

### Requirement: Original fixed UTC offset

An initial request SHALL accept only a fixed signed UTC offset in minutes from −1439 through +1439, default zero. Preserve the original offset and NOW across chunks, retries, history, navigation and all incremental intervals including partial delivery. Execution SHALL be independent of system timezone and regional data. Invalid offsets and out-of-range instants SHALL yield distinct diagnostics without retaining a transaction.

#### Scenario: Independent queries

- **WHEN** two initial requests resolve the same local noon with offsets +60 and −300
- **THEN** they use 11:00 and 17:00 UTC respectively and each continuation retains its own offset

#### Scenario: Offset limits

- **WHEN** a caller supplies either endpoint or a value beyond it
- **THEN** both endpoints are accepted and values outside the range are rejected before calendar calculations

#### Scenario: Retry and incremental delivery

- **WHEN** a caller retries a historical page or resumes an incremental interval after the clock has advanced
- **THEN** the same NOW and offset apply to all sources and navigation filters

### Requirement: Immutable typed parameter values

A logical query SHALL retain validated caller-owned values through chunks, searches, pagination, increments and retries. Require exactly one matching value for every declaration, including unused declarations. Reject extra data, invalid NULLs and incompatible types. Retain scalar types through NULL and support typed tuples and lists of representable elements.

#### Scenario: Independent execution

- **WHEN** two independent queries reuse one analysis with different values
- **THEN** resuming the first uses its original parameters, NOW, offset and coordinates

#### Scenario: Missing or invalid data

- **WHEN** a declared value is missing or incompatible
- **THEN** binding reports the parameter error before reading events

### Requirement: Delivery of source minutes

Both chunk and individual retrieval SHALL deliver the nullable offset alongside absolute time, without an extra stored timestamp.

#### Scenario: Unknown offset

- **WHEN** an event has no source offset
- **THEN** delivery preserves the absolute instant and leaves the offset absent
