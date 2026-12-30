# WeaveQL query scopes Specification

## Purpose

Define semantic validity of source, projection, filtering, grouping and ordering in a query. The same rules apply independently to nested queries.

## Requirements

### Requirement: Source and field scope

An omitted source SHALL use the [event schema](../weaveql-types/spec.md). Explicit FROM must produce a collection of records. Its expression has no current row. A nested query establishes its own scope. Named and predefined fields resolve by their exact field names within the current source. An outer query may reference projected aliases through either a nested query or a binding.

#### Scenario: Computed alias

- **WHEN** a bound query projects hostname and a computed latency and supplies FROM
- **THEN** the outer filter resolves latency to the second slot and cannot see omitted pid

#### Scenario: Invalid source

- **WHEN** FROM receives a single record, a list or a projected collection of integers
- **THEN** analysis reports invalid_source

#### Scenario: No implicit correlation

- **WHEN** a nested filter names a field present only on the outer source
- **THEN** the inner scope reports unknown_field

### Requirement: Ordered output

Each explicit projection SHALL supply a value per row without implicit collection scalarization. An alias supplies the output name, otherwise a field retains its name and an unnamed computation uses column_N with its one-based projection position. Duplicate output names are invalid. Empty SELECT preserves the entire input schema. A subquery remains a collection of records even with one column.

#### Scenario: Computed column

- **WHEN** a second projection computes an expression without an alias
- **THEN** its output name is column_2 and its inferred type is preserved

#### Scenario: Name clash

- **WHEN** one projection preserves tag and another aliases pid to tag
- **THEN** analysis reports duplicate_output

#### Scenario: Unreduced projection

- **WHEN** a SELECT item is a collection of integers from another query
- **THEN** analysis rejects it rather than selecting an arbitrary element

### Requirement: Predicate scope

WHERE and HAVING SHALL require scalar Boolean types, allowing nullable Boolean. WHERE cannot use a group aggregate of its own query. Current projection aliases do not introduce fields into the input scope. HAVING requires grouping or a current group aggregate. Reductions over independent explicit sequences do not establish a current group.

#### Scenario: Nested predicate

- **WHEN** WHERE tests existence of an independent subquery
- **THEN** its scalar Boolean is accepted

#### Scenario: Lifted predicate

- **WHEN** WHERE receives a collection of Boolean results
- **THEN** analysis reports invalid_predicate

#### Scenario: Premature aggregation

- **WHEN** WHERE compares the current group COUNT with zero
- **THEN** invalid_aggregate identifies COUNT

#### Scenario: No groups

- **WHEN** a plain ungrouped projection has HAVING with a Boolean literal
- **THEN** analysis reports invalid_grouping

### Requirement: Group validity

GROUP BY keys SHALL be comparable expressions without current group aggregates. A group aggregate in SELECT, HAVING or ORDER BY or a nonempty grouping list activates group checks. In those scopes each current-row field outside a group aggregate must be covered by a resolved group expression. Derived uses of grouped fields are valid. Implicit all-fields selection checks every field. Group aggregates cannot nest in one scope or be used without a query source.

#### Scenario: Derived expression

- **WHEN** the query groups by severity and selects severity plus one and COUNT
- **THEN** both projections are valid

#### Scenario: One-way derivation

- **WHEN** the group key is lower(tag) and the projection is raw tag
- **THEN** invalid_grouping identifies tag

#### Scenario: Nested aggregate

- **WHEN** SUM consumes arithmetic containing AVG of a current field
- **THEN** analysis reports invalid_aggregate for SUM

#### Scenario: Independent scopes

- **WHEN** an inner grouped projection exposes a numeric total and an outer query aggregates that column
- **THEN** each aggregation belongs to its own query and is accepted

### Requirement: Ordering resolution

ORDER BY SHALL accept ascending or descending comparable keys. A standalone field name may refer to an output slot. A different input expression under the same name makes the reference ambiguous. Other expressions use input scope. Group checks apply to ordering as well as selected values. Analysis retains key order and the optional limit.

#### Scenario: Order by alias

- **WHEN** a grouped query sorts by a unique COUNT alias descending
- **THEN** the ordering references the resolved projection index and direction

#### Scenario: Shadowed key

- **WHEN** pid is aliased to tid while the input already has tid and the order key is tid
- **THEN** analysis reports ambiguous_field

#### Scenario: Invalid sort

- **WHEN** a sort expression yields a list or collection
- **THEN** analysis reports invalid_ordering
