## ADDED Requirements

### Requirement: Preview across asynchronous turns

The viewport controller SHALL suppress new automatic event calls throughout preview, including retries and completion pumps. Navigation timing SHALL remain independent of database observation and page progress.

#### Scenario: Delayed shared flight

- **WHEN** one consumer previews while a second still needs an existing request
- **THEN** preserve the second delivery without updating obsolete rows or starting a new call for the previewing tab

#### Scenario: Replacement or suspension

- **WHEN** a query or database generation changes, a tab suspends or closes
- **THEN** cancel its pending settlement and invalidate obsolete dispatch
