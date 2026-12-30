# WeaveQL result types Specification

## Purpose

Define structural type compatibility and projection identity used by [operations](../weaveql-operations/spec.md) and [queries](../weaveql-queries/spec.md).

## Requirements

### Requirement: Scalar and composite shapes

Literal types SHALL distinguish NULL, Boolean, signed 64-bit integer, double precision real, text, UUID and binary. A list is a value with an element type. A collection is a sequence of query results, including projected values. Tuples preserve ordered component types and records preserve ordered names and types. Each level has independent nullability. Literal NULL is nullable. An empty sequence alone does not make its container nullable.

#### Scenario: Nested nullability

- **WHEN** a non-null list contains tuples whose second field can be NULL
- **THEN** neither the list nor the tuple itself acquires that field’s nullability

#### Scenario: Empty result

- **WHEN** a subquery has limit zero
- **THEN** its type is still a non-null collection of its projected record schema

### Requirement: Default event schema

The default source SHALL use an ordinary record with the following ordered non-null fields. The SQL encoding of an identifier does not change its logical query type.

| Positions (1-based) | Fields in order | Type |
| --- | --- | --- |
| 1 | storage_id | UUID |
| 2–8 | counter, record_crc, ring, received_ns, time_base, monotonic_ns, utc_ns | integer |
| 9–10 | hostname, process | text |
| 11–13 | pid, tid, severity | integer |
| 14–16 | tag, message, format | text |
| 17 | blob | binary |

#### Scenario: Event selection

- **WHEN** the default query has an empty projection list
- **THEN** all 17 fields appear in this order

#### Scenario: Unknown event column

- **WHEN** a current event reference names latency with no such source projection
- **THEN** analysis reports unknown_field

### Requirement: Common types for lists and tuples

List construction SHALL unify element shapes recursively. Identical scalar types agree, integer and real promote to real and NULL contributes nullability at its own level. An empty list has an unconstrained NULL element placeholder, distinct from a list containing literal NULL. Tuples permit heterogeneous operands. Merging tuples requires equal arity and compatible corresponding types. Records additionally require identical ordered field references. Sequence kinds must match.

#### Scenario: Computed numeric list

- **WHEN** integer, NULL and real operands form a list
- **THEN** the element type is nullable real and the container is non-null

#### Scenario: Nested empty list

- **WHEN** a list contains an empty list and a list of integers
- **THEN** the common element is a list of non-null integers

#### Scenario: Incompatible values

- **WHEN** a list combines text and integer or differently sized tuples
- **THEN** analysis rejects the list with type_mismatch

### Requirement: Field access and alignment

Explicit field access SHALL require a record or collection of records. It propagates record nullability to the field and preserves collection-level nullability and source identity on projection. A shared subquery target and its binding aliases identify one row sequence. Scalar operations lift element-wise over aligned projections, broadcasting scalar operands and preserving that source. Distinct collection sources SHALL NOT be implicitly zipped. Explicit reductions consume the sequence identity.

#### Scenario: Aligned projections

- **WHEN** arrival and event time come through different bindings of the same query
- **THEN** subtraction yields an integer collection with that same source identity

#### Scenario: Independent queries

- **WHEN** two separately constructed identical queries supply numeric projections to addition
- **THEN** analysis reports unrelated_collections

#### Scenario: Nullable event

- **WHEN** the first record selected from a query is accessed for its blob
- **THEN** the result is nullable binary

#### Scenario: Scalar source

- **WHEN** an integer is used as the source of a field access
- **THEN** analysis reports type_mismatch for that field
