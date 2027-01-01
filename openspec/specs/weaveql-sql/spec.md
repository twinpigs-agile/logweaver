# WeaveQL SQL generation Specification

## Purpose

Compile [analyzed event queries](../weaveql-analysis/spec.md) for retrieval with explicit time and delivery coordinates. See [ADR 0011](../../../docs/adr/0011-weaveql-sql-generation.md) and the [SQLite semantics](../../../docs/weaveql-sql-generation.md).

## Requirements

### Requirement: Portable compilation

A connection-free virtual generator SHALL accept an analyzed program or search with execution time and delivery context. SQLite SHALL emit one deterministic read-only statement with owned typed parameters in contiguous numbered order starting at one, with every slot referenced and fixed schema identifiers. Project ingestion_id and utc_ns together in requested ingestion ID order. Use utc_ns for time. Preserve required predicate and nested fields. Report structured generation failures.

#### Scenario: Independent ownership

- **WHEN** the input contains quotes, embedded zeros, UUIDs or binary data and is destroyed
- **THEN** the result retains exact bind values and no input name becomes SQL syntax

#### Scenario: Invalid representation

- **WHEN** a limit exceeds INT64_MAX or delivery coordinates are inconsistent
- **THEN** compilation reports the corresponding diagnostic

#### Scenario: Unsupported list representation

- **WHEN** a reduction must return a list computed separately for each event as a single SQLite cell
- **THEN** the generator reports unsupported_shape without silently flattening the result

#### Scenario: Backend size limit

- **WHEN** the compiler needs more than 32766 numbered slots
- **THEN** the SQLite generator reports a backend limit without truncating the selection

#### Scenario: Presence only

- **WHEN** a predicate tests the presence of FIRST of aligned PID and literal pairs
- **THEN** the unused literal consumes no slot and every numbered parameter has an owned value

#### Scenario: Binary predicates

- **WHEN** a predicate matches the original blob
- **THEN** the predicate uses the bytes and the main result delivers only matching ID and UTC pairs

#### Scenario: Non-monotonic event time

- **WHEN** two outer events have equal or decreasing occurrence times
- **THEN** both columns come from the same row and only ingestion ID determines retrieval order and seek positions

### Requirement: Main and nested visibility

All event sources SHALL apply every symbolic TimeScope constraint and the supplied upper ingestion watermark. Preserve the complete primary predicate, strict endpoints and a single NOW. Navigation, page limits and start positions apply only to the main result. For descending history SQLite SHALL combine the validated strict position and horizon into a single outer upper bound. Nested sources retain the full horizon.

#### Scenario: Backward seek with nested membership

- **WHEN** descending from position P at or below H while a nested result depends on an event above P
- **THEN** the outer search visits only IDs below P while the nested result can still use every eligible ID through H, and P zero yields no outer rows

#### Scenario: Historical navigation

- **WHEN** a forward or backward request searches for a match around a position at a fixed horizon
- **THEN** it resumes strictly in that direction while nested queries still see the full applicable history

#### Scenario: Incremental continuation

- **WHEN** newly arrived candidates in (L,U] resume after C
- **THEN** results ascend strictly after C through U and nested selections can still see events at or below L

#### Scenario: Empty scope

- **WHEN** a required bound is NULL or the bounds contradict
- **THEN** no rows qualify

#### Scenario: Empty database and retained gaps

- **WHEN** H is zero or a stored historical position has since expired
- **THEN** a zero horizon returns no events and a later page uses a strict ID comparison without assuming consecutive IDs

### Requirement: SQLite expressions

SQLite SHALL preserve adjacent chain comparisons, three-valued predicates, signed integer temporal precision, real division and ascending severity. Reject silent representation changes. Bind external values as data. Apply native ASCII case handling only to text leaves marked NOCASE. By default use binary equality and ordering, literal substring matching, case-sensitive patterns and explicit lengths.

#### Scenario: Checked arithmetic

- **WHEN** an integer temporal result overflows or division uses zero
- **THEN** the result is NULL

#### Scenario: Text with zeros

- **WHEN** text contains an embedded zero followed by a percent sign
- **THEN** literal matching can find the percent sign independently of wildcard matching

#### Scenario: UTF-8 positions

- **WHEN** substring starts at position three in text containing an ASCII letter, a zero byte, a two-byte UTF-8 character and two ASCII characters
- **THEN** the third character is the entire two-byte character and the length of the text is five

#### Scenario: Negative operands

- **WHEN** an integer is divided by two and a negative integer is reduced modulo three
- **THEN** division can return a fractional result and the remainder follows the sign of the dividend

#### Scenario: Text supplied by a caller

- **WHEN** a parameter contains quotes or SQL punctuation
- **THEN** the value occupies a binding slot without contributing SQL syntax

### Requirement: Explicit sequences

SQLite SHALL keep fields of each collection aligned and consume membership candidates independently. Preserve list order and nested ordering with ascending ingestion ID as final tie-breaker. Apply nested limits before reductions. COUNT includes NULL positions. FIRST and LAST use sequence order. SINGLE returns NULL unless exactly one position exists. SUM, AVG and scalar extrema skip NULL and return NULL for no contributing values.

#### Scenario: Tied keys

- **WHEN** a nested query with tied sort keys is limited independently of the main query
- **THEN** derived fields use the same selected events in deterministic order

#### Scenario: Duplicate candidates

- **WHEN** two elements compare equal
- **THEN** membership finds the value, COUNT returns two and SINGLE returns NULL

#### Scenario: Nullable positions

- **WHEN** a nonempty list begins with NULL and ends with a present value
- **THEN** FIRST returns NULL, LAST returns the present value and COUNT includes both positions

#### Scenario: Empty membership

- **WHEN** a NULL probe is compared against an empty candidate set
- **THEN** IN returns false and NOT IN returns true

### Requirement: Recursive SQL values

The compiler SHALL align comparison operands and membership rows by W1 recursive common types, preserving represented numeric values and tuple presence independently of nullable components. Use adjacent common types for chains. Keep logical positions in lists and reductions.

#### Scenario: Compatible absent components

- **WHEN** ((1,2),5,NULL) is compared for equality or membership against (NULL,5,(7,8))
- **THEN** the result and its negation are unknown

#### Scenario: Known difference

- **WHEN** ((1,2),3) is compared with (NULL,4)
- **THEN** equality is false and inequality is true

#### Scenario: Composite presence

- **WHEN** a list contains an absent tuple followed by a tuple of NULLs
- **THEN** FIRST is absent, LAST is present and extrema skip only the absent tuple

### Requirement: Explicit list tables

SQLite SHALL support lists beyond 500 terms within parameter and connection limits using ordered positions, retaining duplicates, correlation, empty lists and NULL values.

#### Scenario: Long list

- **WHEN** a 501-element list includes a final matching value
- **THEN** membership sees that position and LAST returns the final value

### Requirement: Numeric storage and calculation

SQLite SHALL retain INTEGER and REAL operands for comparison and membership through VALUES, bindings, projections and event collections. FIRST, LAST, SINGLE, MIN and MAX SHALL retain the selected numeric value. Perform arithmetic promotion at calculation. SUM follows the logical numeric element kind and AVG returns real. Keep the established empty and NULL behavior.

#### Scenario: Equivalent membership

- **WHEN** integer 9007199254740993 and real 9007199254740992.0 are compared as scalars, nested tuples or via singleton membership
- **THEN** equality and membership are false in both directions

#### Scenario: Candidate order

- **WHEN** the candidates are integer 9007199254740993 and real 1.5 in either order
- **THEN** integer 9007199254740993 matches and real 9007199254740992.0 does not match

#### Scenario: Selection versus arithmetic

- **WHEN** FIRST selects integer 9007199254740993 from a mixed numeric list
- **THEN** comparison preserves that integer and subsequent real arithmetic uses the promoted value

### Requirement: Narrow nested event selections

SQLite SHALL keep logical events complete while avoiding intermediate copies of unrelated attachment and text values for field access. Share FIRST and LAST selections separately by source and operation across aliases in one statement. Preserve order, nested limits, nullable reductions and binary comparisons. Compute requested attachment lengths without carrying the original bytes through the selection.

#### Scenario: Field after reduction

- **WHEN** five events have 4 MiB attachments and a reader allows 64 KiB values with ordinary metadata fitting the limit
- **THEN** selecting PID after FIRST or LAST succeeds and agrees with reducing the projected PID collection

#### Scenario: Shared ordered selection

- **WHEN** several aliases request PID, hostname and severity from the first event of an ordered limited collection
- **THEN** they share one endpoint and omit unused large fields even if LAST is also requested

#### Scenario: Selected attachment

- **WHEN** a nested selection needs only the byte length of a selected attachment
- **THEN** the length is available under the metadata limit and a separate binary comparison under ordinary limits still compares the original bytes

#### Scenario: Missing selection

- **WHEN** SINGLE sees zero or several events or FIRST sees no event
- **THEN** the projected field and its binary length remain NULL

### Requirement: Fixed-offset calendar lowering

SQLite SHALL use integer day numbers and wall-clock nanoseconds. Translate constant local days to half-open UTC ranges on the indexed event timestamp. Each day spans exactly 86,400 seconds. Bind the fixed numeric offset for recurring and dynamic component comparisons. Preserve exact results for negative timestamps, both signed nanosecond limits and thresholds outside that range.

#### Scenario: Local day

- **WHEN** the query selects 1 December 2026 with offset +120
- **THEN** the UTC range starts on 30 November at 22:00 inclusive and ends on 1 December at 22:00 exclusive

#### Scenario: Before the epoch

- **WHEN** the UTC timestamp is minus one nanosecond and the offset is zero
- **THEN** it belongs to the last nanosecond of 31 December 1969

#### Scenario: Extreme instants

- **WHEN** projecting an endpoint with an offset that would overflow signed nanoseconds
- **THEN** the local date and time retain full precision and out-of-range day thresholds preserve the mathematical comparison

### Requirement: Per-event calendar projections

SQLite SHALL use each selected source offset for local_time projections and retain the execution parameter for time. Preserve integer precision, NULL and narrow nested field dependencies.

#### Scenario: Project a selected event

- **WHEN** a query extracts the date of FIRST(events).local_time
- **THEN** SQLite uses the timestamp and offset of the same event without loading its blob
