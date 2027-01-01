# WeaveQL result types Specification

## Purpose

Define structural type compatibility and field collection alignment used by [operations](../weaveql-operations/spec.md) and [queries](../weaveql-queries/spec.md).

## Requirements

### Requirement: Scalar and composite shapes

Literal types SHALL distinguish NULL, Boolean, signed 64-bit integer, double precision real, text, UUID, binary, timestamp, duration, date, time of day and severity. A list is a value with an element type. A collection is a sequence of query results, including field values. Tuples preserve ordered component types and records preserve ordered names and types. Each level has independent nullability. Literal NULL is nullable. An empty sequence alone does not make its container nullable.

#### Scenario: Nested nullability

- **WHEN** a non-null list contains tuples whose second field can be NULL
- **THEN** neither the list nor the tuple itself acquires that field’s nullability

#### Scenario: Empty result

- **WHEN** a subquery has limit zero
- **THEN** its type is still a non-null collection of complete events

#### Scenario: Calendar list compatibility

- **WHEN** a list mixes a date or time of day with a timestamp
- **THEN** analysis rejects the heterogeneous list even though those values support comparison

### Requirement: Default event schema

Queries SHALL return these non-null fields. Time maps to utc_ns.

| Positions (1-based) | Fields in order | Type |
| --- | --- | --- |
| 1 | storage_id | UUID |
| 2–4 | counter, record_crc, ring | integer |
| 5–6 | received_ns, time_base | timestamp |
| 7 | monotonic_ns | duration |
| 8 | time | timestamp |
| 9–10 | hostname, process | text |
| 11–12 | pid, tid | integer |
| 13 | severity | severity |
| 14–16 | tag, message, format | text |
| 17 | blob | binary |

#### Scenario: Temporal origin

- **WHEN** a boot-relative monotonic duration is added to the Unix timestamp time_base
- **THEN** the result is a timestamp and both types store signed 64-bit nanoseconds

#### Scenario: Event selection

- **WHEN** a predicate selects an event
- **THEN** all 17 fields appear in this order

#### Scenario: Unknown event column

- **WHEN** a field reference names ingestion_id, utc_ns or an unknown name
- **THEN** analysis reports unknown_field

### Requirement: Common types for lists and tuples

List construction SHALL unify element shapes recursively. Like scalars agree. Integer and real share logical type real and retain their values. NULL adds nullability at its level. An empty list has an unconstrained NULL element placeholder, distinct from a list containing literal NULL. Tuples permit heterogeneous operands. Merging tuples requires equal arity and compatible corresponding types. Records additionally require identical ordered field references. Sequence kinds must match.

#### Scenario: Computed numeric list

- **WHEN** integer, NULL and real operands form a list
- **THEN** the element type is nullable real and the container is non-null

#### Scenario: Nested empty list

- **WHEN** a list contains an empty list and a list of integers
- **THEN** the common element is a list of non-null integers

#### Scenario: Incompatible values

- **WHEN** a list combines text and integer or differently sized tuples
- **THEN** analysis rejects the list with type_mismatch

#### Scenario: Physical representation in a mixed list

- **WHEN** a list contains integer 9007199254740993 and real 1.5
- **THEN** analysis gives it real element type and its first position retains the exact integer

### Requirement: Field access and alignment

Explicit field access SHALL require a record or collection of records. It propagates record nullability to the field and preserves collection-level nullability and source identity on projection. A shared subquery target and its binding aliases identify one row sequence. Scalar operations lift element-wise over aligned projections, broadcasting scalar operands and preserving that source. Distinct collection sources SHALL NOT be implicitly zipped. Explicit reductions consume the sequence identity.

#### Scenario: Aligned projections

- **WHEN** arrival and event time come through different bindings of the same query
- **THEN** subtraction yields a duration collection with that same source identity

#### Scenario: Independent queries

- **WHEN** two separately constructed identical queries supply numeric fields to addition
- **THEN** analysis reports unrelated_collections

#### Scenario: Nullable event

- **WHEN** the first record selected from a query is accessed for its blob
- **THEN** the result is nullable binary

#### Scenario: Scalar source

- **WHEN** an integer is used as the source of a field access
- **THEN** analysis reports type_mismatch for that field

### Requirement: Severity order

Severity SHALL use the ascending public codes 0 through 7 for trace, debug, info, warning, error, critical, fatal and system in comparisons, sorting and extrema. Severity has no implicit numeric conversion.

#### Scenario: Error threshold

- **WHEN** severity is at least @error
- **THEN** the matching levels in logical order are error, critical, fatal and system
