# Query optimization

## Purpose

Define a deferred post-MVP workflow for backend-independent WeaveQL optimization recommendations. V0.2 provides no administration service.

## ADDED Requirements

### Requirement: Server recommendations

After the MVP, Optimize this query SHALL request zero or more server recommendations for a WeaveQL query. The server SHALL evaluate supported options in light of query cost, existing structures and continuous ingestion. The viewer SHALL use the server without connecting to a database or generating administration SQL.

#### Scenario: A suitable index exists

- **WHEN** the current structures already serve the query well or another index would cost too much to maintain
- **THEN** allow reuse, no physical change or an empty recommendation list without changing the database

#### Scenario: Limited backend evidence

- **WHEN** reliable cost estimates or online creation, progress, statistics or cancellation capabilities are absent
- **THEN** show unknown costs or benefits honestly, identify write risks and offer only supported actions

### Requirement: Authorized asynchronous administration

The post-MVP server SHALL require separate administrative privileges and explicit approval before applying a change. The viewer SHALL remain responsive through execution, reporting outcomes and providing progress and cancellation where supported.

#### Scenario: Ordinary reader or declined recommendation

- **WHEN** a reader attempts to apply a recommendation without authorization or the user cancels before approval
- **THEN** leave the database unchanged

#### Scenario: Approved change

- **WHEN** an authorized user approves a supported recommendation
- **THEN** execute asynchronously and report completion or failure without making viewing depend on completion

### Requirement: Protected mandatory structures

Future validation SHALL distinguish approved optional optimizations from mandatory structures. Optional changes SHALL preserve WeaveQL semantics, event identity and content, ingestion numbering, historical pagination and incremental acknowledgment.

#### Scenario: Removal and reopening

- **WHEN** an authorized administrator removes an approved optional index and reopens the database
- **THEN** preserve the mandatory layout and query results for the same data and context
- **AND** refuse attempts to remove a mandatory index or substitute an optional one for it
