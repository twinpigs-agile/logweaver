# Spec Delta

## ADDED Requirements

### Requirement: Independent snapshot destination

Callers SHALL provide a writable array independent of the complete source storage, including metadata and other rings. Once acquired, validation, iterators and field views SHALL depend only on captured values and the live unchanged destination. Acquisition SHALL treat the cached offset solely as a geometric hint.

#### Scenario: Original storage released

- **WHEN** the source ring and mapping are destroyed after acquisition of a valid full snapshot
- **THEN** the consumer can validate and iterate it while keeping the destination unchanged
