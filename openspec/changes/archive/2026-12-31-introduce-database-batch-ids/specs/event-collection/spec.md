# Spec Delta

## ADDED Requirements

### Requirement: Database-local collection order

Collection SHALL preserve source identity, event time, collision decisions and per-ring progress independently of database batch identifiers. Distinct store transactions inserting rows SHALL receive increasing identifiers within their destination database. The collector SHALL leave allocation to the database outside storage ownership.

#### Scenario: Interleaved sources

- **WHEN** an older event from another storage or ring is collected after a newer event
- **THEN** the later insertion has a higher batch identifier regardless of its counter or UTC

#### Scenario: Independent databases

- **WHEN** two databases ingest identical original events in different orders
- **THEN** the stored identities and CRCs agree while batch identifiers follow each database's own commits

#### Scenario: Uncertain commit

- **WHEN** a successful commit loses its acknowledgement and collection retries
- **THEN** committed rows keep their identifiers and only additional rows can advance the watermark
