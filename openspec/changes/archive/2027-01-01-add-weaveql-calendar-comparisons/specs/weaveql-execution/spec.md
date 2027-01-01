## ADDED Requirements

### Requirement: Original execution timezone

An initial request SHALL accept an IANA zone name, defaulting to UTC independently of host settings. Retain the identifier with NOW through retries, history, searches and all increments. Resolve local date-times using C++20 zone data. Explicit offsets determine the instant independently. Report unknown zones, unavailable data, ambiguous or missing local times and out-of-range instants without retaining a transaction.

#### Scenario: Reuse in another zone

- **WHEN** independent UTC and Belgrade queries resolve the same local noon on 1 July 2026
- **THEN** they use 12:00 and 10:00 UTC respectively and each continuation preserves its zone

#### Scenario: Local gap and fold

- **WHEN** a local timestamp names a skipped or repeated time without an offset
- **THEN** the corresponding generation diagnostic reaches the caller and the reader is available for another request

#### Scenario: Zone lookup

- **WHEN** the requested zone is unknown or the timezone database is unavailable
- **THEN** generation reports the corresponding diagnostic without switching zones and UTC remains independently usable
