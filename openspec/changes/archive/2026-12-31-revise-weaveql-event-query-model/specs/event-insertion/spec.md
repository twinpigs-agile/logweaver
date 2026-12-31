## MODIFIED Requirements

### Requirement: Independent routing

Routed writes SHALL select the persisted severity route. Ordinary routed writes reject system severity. Internal system writes set code 7 explicitly. INFO remains the entry default. Routing indexes the mapping directly by code. Indexed writes bypass routing while retaining a valid supplied level. Only the selected history may change.

#### Scenario: Shared route

- **WHEN** fatal and critical map to the same index
- **THEN** both appear there in counter order and retain their distinct severities

#### Scenario: Bad index

- **WHEN** an indexed write names a nonexistent ring
- **THEN** the write reports invalid_index without reserving a counter
