## MODIFIED Requirements

### Requirement: Program and query structure

A program SHALL preserve ordered named expression bindings and one main query containing only a required predicate. A nested event query carries an optional predicate, ordered sort keys with individual directions (ascending by default) and an optional unsigned 64-bit limit. All logical results are collections of complete events. Physical identifier delivery SHALL NOT introduce language projections or change the nested event type.

#### Scenario: Default query

- **WHEN** a nested query is constructed with no clauses
- **THEN** it requests all events in the common scope without a local limit

#### Scenario: Zero limit

- **WHEN** a nested query explicitly requests zero
- **THEN** the IR preserves zero as distinct from an absent limit
