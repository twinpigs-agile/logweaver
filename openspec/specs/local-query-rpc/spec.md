# Local query RPC

## Purpose

Specify the optional N1 test transport between cooperating native processes.
The prototype exercises the existing SQLite and WeaveQL contracts on synthetic
data. It does not define production deployment or enable a daemon endpoint.

## Requirements

### Requirement: Isolated prototype

The optional native prototype SHALL use generated Cap’n Proto two-party RPC on explicit loopback with an OS-assigned port, a fresh test database and no changes to normal daemon startup or client dependencies.

#### Scenario: Isolated run

- **WHEN** the fixture starts and ends
- **THEN** only its cooperating processes use the temporary endpoint and data and both processes exit

### Requirement: Caller-owned pages

The reader SHALL use native analysis, binding and execution. Preserve scalar and composite declarations, typed NULL, nanoseconds, source diagnostics and original UUID, clock, offset, parameters, horizon, direction and remaining interval coordinates. Deliver one page with start metadata once, zero or more ordered pushes and exactly one acknowledged finish on success. Failure or cancellation MUST NOT imply exhaustion.

#### Scenario: Deferred consumer

- **WHEN** acceptance of an earlier block is pending
- **THEN** later callbacks and successful completion wait while independent calls can progress

#### Scenario: Retry and replacement

- **WHEN** client-held coordinates are replayed after reconnect
- **THEN** the same database can resume and a different UUID yields a structured mismatch

### Requirement: Bounded reads and observation

Workers SHALL own independent connections and release transactions before transmission. Bound jobs, chunks, callbacks and response sizes. Complete event lookup SHALL preserve order, duplicate and missing positions, byte strings, optional offsets and attachment metadata. Attachment bytes SHALL use separate range calls. Notify observers of initial and coalesced current state without retaining filters.

#### Scenario: Expiration and limits

- **WHEN** rows expire or a request exceeds its budget
- **THEN** lookup preserves missing slots or returns a structured error without partial success

#### Scenario: Cancellation and release

- **WHEN** a pending operation or subscription is dropped
- **THEN** its work is released without interrupting other operations

### Requirement: Typed validation and execution

The reader SHALL translate textual programs, optional navigation and declarations into the native analyzer and return categorized diagnostics with source locations where available. Only execution SHALL require bound values.

#### Scenario: Unbound declaration

- **WHEN** a valid predicate uses a declared parameter with no supplied value
- **THEN** validation can succeed and execution reports a binding error

#### Scenario: Incomplete navigation

- **WHEN** a navigation expression fails to parse after a valid main program
- **THEN** the diagnostic identifies navigation and preserves the native UTF-8 byte span, line and column

### Requirement: Page completion

The service SHALL await an ordinary finish after all prior pushes on the same receiver. Handlers SHALL accept IDs into owned storage before acknowledgment. The caller SHALL advance an incremental watermark only on successful exhaustion of the fixed interval.

#### Scenario: Empty interval

- **WHEN** no row in the interval matches
- **THEN** finish carries start metadata, the upper bound, empty IDs and exhausted

#### Scenario: Error after delivery

- **WHEN** a push rejects or execution fails after an accepted prefix
- **THEN** query rejects or returns an error and the prefix cannot commit a successful page

#### Scenario: Further arrivals

- **WHEN** a partially delivered increment resumes after a new arrival beyond its upper bound
- **THEN** it retains the original upper bound and excludes that arrival

### Requirement: Independent operations

A delayed receiver SHALL permit unrelated reads with available resources. The prototype SHALL deliver attachment bytes only by explicit ranges and SHALL keep at most one notification pending per subscription.

#### Scenario: Slow observer

- **WHEN** multiple commits occur while the initial callback is pending
- **THEN** the next state read can report the latest watermark without replaying each intermediate value

#### Scenario: Concurrent range

- **WHEN** a push is held while a separate attachment range is requested
- **THEN** the range can complete with its actual offset, total size and selected bytes before the push is released
