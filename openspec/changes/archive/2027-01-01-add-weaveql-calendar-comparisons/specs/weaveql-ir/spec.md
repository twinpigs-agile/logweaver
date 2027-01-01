## MODIFIED Requirements

### Requirement: Separate time context

The IR SHALL distinguish timestamp and duration literals from integers. The main predicate supplies the common time bounds. An execution context supplies one IANA timezone (UTC by default) and original NOW timestamp shared by all bindings, nested queries, historical pages, searches, retries and incremental intervals. The analyzed program stores no clock sample, ingestion coordinates, page size or delivery direction.

#### Scenario: Unbounded interval

- **WHEN** only a mandatory lower bound is supplied
- **THEN** the analyzed upper boundary list is empty

#### Scenario: Independent contexts

- **WHEN** two different NOW samples accompany the same program
- **THEN** the variable and predicate nodes remain unchanged

#### Scenario: Subsequent interval

- **WHEN** the query started at noon and an increment begins at 15:00
- **THEN** NOW still denotes noon

#### Scenario: Local literals

- **WHEN** an expression contains a Gregorian date, nanoseconds since midnight or their combination
- **THEN** dates and times have distinct types and a combined value denotes a timestamp resolved from the supplied offset or, without one, from the execution timezone
