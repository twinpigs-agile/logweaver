## MODIFIED Requirements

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
