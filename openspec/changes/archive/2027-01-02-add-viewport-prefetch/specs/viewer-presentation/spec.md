## ADDED Requirements

### Requirement: Local viewport ownership

Each tab SHALL retain immutable body references under separate count and byte limits, prefer visible rows and evict by logical row distance. Painting SHALL only inspect bounded local state without initiating retrieval, waiting for RPC or rebuilding the presentation.

#### Scenario: Partially ready view

- **WHEN** some bodies are available while others are unrequested, loading, missing or failed
- **THEN** expose each state locally with the original key and report changed identities for targeted redraw

#### Scenario: Visible pressure

- **WHEN** simultaneous large events exceed normal and additional bounded visible capacity
- **THEN** keep admitted bodies, expose pressure for the remainder and avoid automatic refetch loops

#### Scenario: Chronological insertion

- **WHEN** an anchor moves after backfill or late arrivals
- **THEN** reuse matching identities, recompute proximity around the restored range and fetch only relevant misses

### Requirement: Bounded viewport demand

Updates SHALL coalesce demand and prioritize visible over adjacent and speculative rows, bounding queued and active work independently of total index size.

#### Scenario: Rapid reversal

- **WHEN** the user reverses scrolling and then stops
- **THEN** bias demand toward motion, rebalance on explicit stop, retain useful overlap and discard obsolete demand without periodic wakeups

#### Scenario: Inactive tab

- **WHEN** the owner suspends a tab and trims local ownership
- **THEN** stop its speculative activity while preserving the lightweight index and independent inspection snapshots
