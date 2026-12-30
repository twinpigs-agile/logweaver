# Spec Delta

## ADDED Requirements

### Requirement: Live positions and copied cursors

Readers SHALL borrow live ring storage under the existing synchronization contract. A physical position, iterator, record and its fields require the corresponding ring and unchanged relevant bytes. A cursor SHALL contain only copied values, retaining no storage reference. Consumers MUST keep cursors scoped to the original identity and ring.

#### Scenario: Access ends

- **WHEN** a reader releases ownership and the ring changes before reacquisition
- **THEN** the consumer obtains fresh positions and can resume using copied cursor values under the existing stale hint rules

### Requirement: Scope of fast reads

Counts and endpoints SHALL describe the selected usable completed state only. Success SHALL NOT imply that both state slots agree, that all links are valid or that payload integrity has been checked.

#### Scenario: Missing backup state

- **WHEN** the completed state remains usable but its required backup is missing
- **THEN** a count can still be read and full validation reports invalid state
