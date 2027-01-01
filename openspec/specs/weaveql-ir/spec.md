# WeaveQL intermediate representation Specification

## Purpose

Define in-memory construction and traversal independently of semantic validity. Operation names identify IR opcodes. This capability defines neither a textual grammar nor evaluation or database behavior.

## Requirements

### Requirement: Program and query structure

A program SHALL preserve ordered named expression bindings and one main query containing only a required predicate. A nested event query carries an optional predicate, ordered sort keys with individual directions (ascending by default) and an optional unsigned 64-bit limit. All logical results are collections of complete events. Physical identifier delivery SHALL NOT introduce language projections or change the nested event type.

#### Scenario: Default query

- **WHEN** a nested query is constructed with no clauses
- **THEN** it requests all events in the common scope without a local limit

#### Scenario: Zero limit

- **WHEN** a nested query explicitly requests zero
- **THEN** the IR preserves zero as distinct from an absent limit

### Requirement: Recursive expression ownership

Expressions SHALL distinguish scalar literals, field references, variables, named constants, ordered comparison chains, ordered opcode operands, nested queries and explicit field access. Named fields remain distinct from text, variables and predefined fields. Copies own mutable literal bytes, names and operand vectors and may share immutable recursive targets. Variant traversal must reach nested predicates, chain operands, field sources and sort keys without executing them.

#### Scenario: Copied binary literal

- **WHEN** the original program and its embedded-zero string and binary vectors are changed or destroyed
- **THEN** the copy retains the original bytes and its nested expressions remain accessible

#### Scenario: Composite expression

- **WHEN** an ordered tuple of three fields is compared with a tuple of variables
- **THEN** visitation sees each operand in construction order

#### Scenario: Invalid yet representable

- **WHEN** an addition is constructed with one operand
- **THEN** the IR retains that operand and the [analyzer](../weaveql-analysis/spec.md) rejects the arity

### Requirement: Separate time context

The IR SHALL distinguish timestamp and duration literals from integers. The main predicate supplies the common time bounds. An execution context supplies one fixed signed UTC offset in minutes (zero by default) and original NOW timestamp shared by all bindings, nested queries, historical pages, searches, retries and incremental intervals. The analyzed program stores no clock sample, ingestion coordinates, page size or delivery direction.

#### Scenario: Unbounded interval

- **WHEN** only a mandatory lower bound is supplied
- **THEN** the analyzed upper boundary list is empty

#### Scenario: Independent contexts

- **WHEN** two different NOW samples accompany the same program
- **THEN** the variable and predicate nodes remain unchanged

#### Scenario: Subsequent interval

- **WHEN** the query started at noon and an increment begins at 15:00
- **THEN** NOW still denotes noon

#### Scenario: Local literals

- **WHEN** an expression contains a Gregorian date, nanoseconds since midnight or their combination
- **THEN** dates and times have distinct types and a combined value denotes a timestamp resolved from the supplied offset or, without one, from the execution offset

#### Scenario: Explicit literal precedence

- **WHEN** a local 14:30 literal carries +120 and the execution offset is +60
- **THEN** the instant is 12:30 UTC and its projected time is 13:30

### Requirement: Named constants and chains

The IR SHALL distinguish a constant name without its @ prefix from a variable, field and text. A chain stores operands in order with one ordering operator per adjacent pair. Each interior expression occurs once.

#### Scenario: Severity interval

- **WHEN** a warning-to-error interval is built
- **THEN** the chain contains two named constants around one severity field and two operators

### Requirement: Comparison and projection context

Textual expressions SHALL retain source locations and comparison-local NOCASE without requiring locations on programmatic expressions. Represent local_time as a distinct field whose offset survives selection and timestamp arithmetic without shifting UTC.

#### Scenario: Same instant

- **WHEN** an event has a known offset
- **THEN** time and local_time compare equal as instants and can have different calendar dates
