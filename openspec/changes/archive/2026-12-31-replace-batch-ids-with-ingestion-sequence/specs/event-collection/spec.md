## MODIFIED Requirements

### Requirement: Database-local collection order

Collection SHALL preserve source identity, event time, collision decisions and per-ring progress independently of database ingestion identifiers. Every newly inserted event SHALL receive a distinct increasing identifier in commit order and within each snapshot in iteration order. The collector SHALL leave allocation to the database outside storage ownership.

#### Scenario: Interleaved sources

- **WHEN** an older event from another storage or ring is collected after a newer event
- **THEN** the later insertion has a higher ingestion identifier regardless of its counter or UTC

#### Scenario: Independent databases

- **WHEN** two databases ingest identical original events in different orders
- **THEN** the stored identities and CRCs agree while ingestion identifiers follow insertion order within each database

#### Scenario: Uncertain commit

- **WHEN** a successful commit loses its acknowledgement and collection retries
- **THEN** committed rows keep their identifiers and only additional rows can advance the watermark
