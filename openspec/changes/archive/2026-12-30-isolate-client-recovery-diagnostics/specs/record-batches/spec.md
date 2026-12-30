# Spec Delta

## ADDED Requirements

### Requirement: Independent packed destination

Callers SHALL supply writable output separate from the complete original storage. Batch iterators, records and fields SHALL borrow only the live unchanged copied prefix, independently of the original mapping.

#### Scenario: Source reused

- **WHEN** a source ring changes after a successful packed copy
- **THEN** the unchanged copied prefix remains available for validation and traversal in original order
