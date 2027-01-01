## ADDED Requirements

### Requirement: Comparison and projection context

Textual expressions SHALL retain source locations and comparison-local NOCASE without requiring locations on programmatic expressions. Represent local_time as a distinct field whose offset survives selection and timestamp arithmetic without shifting UTC.

#### Scenario: Same instant

- **WHEN** an event has a known offset
- **THEN** time and local_time compare equal as instants and can have different calendar dates
