## MODIFIED Requirements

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
