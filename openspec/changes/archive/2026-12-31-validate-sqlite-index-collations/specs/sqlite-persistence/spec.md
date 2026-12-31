## ADDED Requirements

### Requirement: Effective range indexes

Schema 3 SHALL require two non-partial indexes on events, unique events_ingestion_id on ingestion_id and non-unique events_utc_ns on utc_ns. Each MUST have exactly one ordinary key column with effective BINARY collation. Ignore auxiliary columns, ordering direction, formatting and whether BINARY is explicit. A mismatch SHALL raise a database error without changing the file.

#### Scenario: Equivalent traversal

- **WHEN** a current database uses implicit or explicit BINARY in either direction and SQLite includes auxiliary primary key columns
- **THEN** reopening accepts both indexes and ordinary ordered ingestion and UTC intervals support indexed range searches including limited pages

#### Scenario: Incompatible keys

- **WHEN** either index is missing, partial, has wrong uniqueness, uses an expression, the wrong column, extra keys, NOCASE or RTRIM
- **THEN** reopening rejects the database with its original schema and contents intact
