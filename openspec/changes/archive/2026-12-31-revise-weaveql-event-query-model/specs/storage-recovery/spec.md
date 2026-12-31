## MODIFIED Requirements

### Requirement: Identity and configuration authority

Repair SHALL retain the storage UUID. It may restore one damaged replica from the other and select a newer clock generation only for compatible identities and configuration fingerprints. Conflicting identities, missing trustworthy identity or recognized unsupported versions including v6 prevent recovery. If neither partition copy is usable, supplied original sizes and a surviving, supplied or default all-zero mapping must reproduce the bound configuration generation and checksum.

#### Scenario: Edge overwritten

- **WHEN** one end of storage is destroyed while the other metadata copies remain valid
- **THEN** the intact copies permit reconstruction under the original UUID

#### Scenario: Both tables lost

- **WHEN** the proposed fallback has the correct total but a different partition fingerprint
- **THEN** repair rejects it

#### Scenario: No identity

- **WHEN** both UUID-bearing copies are invalid
- **THEN** repair fails without inventing a UUID
