# Spec Delta

## ADDED Requirements

### Requirement: Batch history through expiration

Retention SHALL continue selecting by event UTC. Cleanup and ordinary maintenance SHALL leave the persistent ingestion watermark, surviving batch identifiers and checkpoints unchanged.

#### Scenario: Partial batch

- **WHEN** only some events from one insertion transaction precede the cutoff
- **THEN** only those events expire and the other rows retain their batch identifier

#### Scenario: Entire history removed

- **WHEN** expiration removes the last surviving event of every batch
- **THEN** the next successful insertion uses the next identifier after the retained watermark
