## MODIFIED Requirements

### Requirement: Main and nested visibility

All event sources SHALL apply every symbolic TimeScope constraint and the supplied upper ingestion watermark. Preserve the complete primary predicate, strict endpoints and a single NOW. Navigation, page limits and start positions apply only to the main result. For descending history SQLite SHALL combine the validated strict position and horizon into a single outer upper bound. Nested sources retain the full horizon.

#### Scenario: Backward seek with nested membership

- **WHEN** descending from position P at or below H while a nested result depends on an event above P
- **THEN** the outer search visits only IDs below P while the nested result can still use every eligible ID through H, and P zero yields no outer rows

#### Scenario: Historical navigation

- **WHEN** a forward or backward request searches for a match around a position at a fixed horizon
- **THEN** it resumes strictly in that direction while nested queries still see the full applicable history

#### Scenario: Incremental continuation

- **WHEN** newly arrived candidates in (L,U] resume after C
- **THEN** results ascend strictly after C through U and nested selections can still see events at or below L

#### Scenario: Empty scope

- **WHEN** a required bound is NULL or the bounds contradict
- **THEN** no rows qualify

#### Scenario: Empty database and retained gaps

- **WHEN** H is zero or a stored historical position has since expired
- **THEN** a zero horizon returns no events and a later page uses a strict ID comparison without assuming consecutive IDs
