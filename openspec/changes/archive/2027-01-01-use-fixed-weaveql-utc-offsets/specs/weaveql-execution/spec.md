## ADDED Requirements

### Requirement: Original fixed UTC offset

An initial request SHALL accept only a fixed signed UTC offset in minutes from −1439 through +1439, default zero. Preserve the original offset and NOW across chunks, retries, history, navigation and all incremental intervals including partial delivery. Execution SHALL be independent of system timezone and regional data. Invalid offsets and out-of-range instants SHALL yield distinct diagnostics without retaining a transaction.

#### Scenario: Independent queries

- **WHEN** two initial requests resolve the same local noon with offsets +60 and −300
- **THEN** they use 11:00 and 17:00 UTC respectively and each continuation retains its own offset

#### Scenario: Offset limits

- **WHEN** a caller supplies either endpoint or a value beyond it
- **THEN** both endpoints are accepted and values outside the range are rejected before calendar calculations

#### Scenario: Retry and incremental delivery

- **WHEN** a caller retries a historical page or resumes an incremental interval after the clock has advanced
- **THEN** the same NOW and offset apply to all sources and navigation filters

## REMOVED Requirements

### Requirement: Original execution timezone

**Reason**: ADR 0015 replaces regional rules and transition handling with fixed offsets.
**Migration**: Use Original fixed UTC offset with caller-supplied signed minutes and a constant 86,400-second day.
