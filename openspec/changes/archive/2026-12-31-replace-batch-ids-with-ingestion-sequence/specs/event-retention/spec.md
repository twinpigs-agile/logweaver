## REMOVED Requirements

### Requirement: Batch history through expiration

**Reason**: The ordering unit is now an individual event.
**Migration**: Preserve the per-event ingestion sequence across cleanup.

## ADDED Requirements

### Requirement: Ingestion sequence through expiration

Retention SHALL continue selecting by event UTC. Cleanup and ordinary maintenance SHALL leave the persistent ingestion watermark, surviving ingestion identifiers and checkpoints unchanged.

#### Scenario: Partial expiration

- **WHEN** only some events from one insertion transaction precede the cutoff
- **THEN** only those events expire and surviving rows retain their identifiers even across gaps

#### Scenario: Entire history removed

- **WHEN** expiration removes the last surviving event
- **THEN** the next successful insertion uses the next identifier after the retained watermark
