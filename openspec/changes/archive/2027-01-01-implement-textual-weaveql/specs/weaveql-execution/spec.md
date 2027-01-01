## ADDED Requirements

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
