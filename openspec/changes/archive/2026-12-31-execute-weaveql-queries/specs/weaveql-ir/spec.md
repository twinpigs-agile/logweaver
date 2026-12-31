## MODIFIED Requirements

### Requirement: Separate time context

The IR SHALL distinguish timestamp and duration literals from integers. The main predicate supplies the common time bounds. An execution context supplies one original NOW timestamp shared by all bindings, nested queries, historical pages, searches, retries and incremental intervals. The analyzed program stores no clock sample, ingestion coordinates, page size or delivery direction.

#### Scenario: Unbounded interval

- **WHEN** only a mandatory lower bound is supplied
- **THEN** the analyzed upper boundary list is empty

#### Scenario: Independent contexts

- **WHEN** two different NOW samples accompany the same program
- **THEN** the variable and predicate nodes remain unchanged

#### Scenario: Subsequent interval

- **WHEN** the query started at noon and an increment begins at 15:00
- **THEN** NOW still denotes noon
