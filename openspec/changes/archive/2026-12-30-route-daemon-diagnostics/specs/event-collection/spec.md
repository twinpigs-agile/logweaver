# Spec Delta

## ADDED Requirements

### Requirement: Collector diagnostic boundaries

Rollback, collision and consistency reports SHALL attempt non-evicting SYSTEM insertion. Secondary reporting SHALL follow storage release and completion of any related transaction. It SHALL preserve durable results, cursor progress, collision aggregation and immediate retry suppression. The collector SHALL attempt a direct operator notice for a consistency failure even when locally recorded.

#### Scenario: Full diagnostic ring after commit

- **WHEN** a committed collision report cannot fit
- **THEN** the collector attempts one secondary aggregate after release and continues without repeating it for the same immediate retry

#### Scenario: Unavailable reconciliation report

- **WHEN** an advanced counter floor cannot be reported to either destination
- **THEN** the floor stays advanced and reconciliation retains its original result
