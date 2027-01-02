# Local query RPC

## Purpose

Specify native loopback communication for the optional embedded query service
and the isolated component fixture. Both exercise the existing SQLite and
WeaveQL contracts. External deployment is outside the scope of this capability.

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

The service SHALL await an ordinary finish after all prior pushes on the same receiver. Handlers SHALL accept paired ingestion IDs and UTC nanoseconds into owned storage before acknowledgment. The caller SHALL advance an incremental watermark only on successful exhaustion of the fixed interval.

#### Scenario: Empty interval

- **WHEN** no row in the interval matches
- **THEN** finish carries start metadata, the upper bound, empty entries and exhausted

#### Scenario: Error after delivery

- **WHEN** a push rejects or execution fails after an accepted prefix
- **THEN** query rejects or returns an error and the prefix cannot commit a successful page

#### Scenario: Further arrivals

- **WHEN** a partially delivered increment resumes after a new arrival beyond its upper bound
- **THEN** it retains the original upper bound and excludes that arrival

#### Scenario: Protocol boundary

- **WHEN** a peer uses the earlier ID-only reader contract
- **THEN** reject the incompatible call before an omitted timestamp can appear as a valid zero

#### Scenario: Delivery capacity

- **WHEN** native chunks and physical blocks differ in size
- **THEN** preserve each pair through assembly and fences and charge 16 bytes per entry for native, pending and outstanding payloads before admission

### Requirement: Independent operations

A delayed receiver SHALL permit unrelated reads with available resources. The prototype SHALL deliver attachment bytes only by explicit ranges and SHALL keep at most one notification pending per subscription.

#### Scenario: Slow observer

- **WHEN** multiple commits occur while the initial callback is pending
- **THEN** the next state read can report the latest watermark without replaying each intermediate value

#### Scenario: Concurrent range

- **WHEN** a push is held while a separate attachment range is requested
- **THEN** the range can complete with its actual offset, total size and selected bytes before the push is released

### Requirement: Shared native server

The optional server SHALL multiplex connections on KJ and dispatch bounded per-client work in fair turns to a shared pool of thread-confined SQLite readers. The independent writer SHALL be able to commit without waiting for delivery or query admission.

#### Scenario: Saturated readers

- **WHEN** two clients suspend delivery at the query limit
- **THEN** excess queries fail while commits and admitted independent work can progress

#### Scenario: Cancellation during SQL

- **WHEN** a client drops a query in active SQLite execution
- **THEN** the worker can interrupt it cooperatively and reuse the reader after releasing statements and the transaction

#### Scenario: Shutdown

- **WHEN** shutdown begins with queued jobs, callbacks and observations
- **THEN** admission stops, operations are cancelled and workers join without waiting for client acknowledgment

### Requirement: Resource lifetime

The server SHALL bound decoded inputs, connections, observers, jobs, queries, ordinary work and delivery bytes per connection and globally. Retain bulk response reservations through delivery. Allow a distinct single-event budget within protocol limits.

#### Scenario: Outstanding replies

- **WHEN** completed replies still occupy the available delivery budget
- **THEN** further bulk work returns a resource error until reservations are released

#### Scenario: Single large payload

- **WHEN** a single event exceeds the aggregate budget
- **THEN** deliver it completely within its own allowance or return a limit error without truncation

### Requirement: Committed publication

The publisher SHALL coalesce committed state across threads without a SQLite poll per observer. Observers SHALL receive an initial state and eventually the latest state while able to accept callbacks.

#### Scenario: Commit during registration

- **WHEN** state advances during registration or a pending callback
- **THEN** the latest state remains observable after acceptance without an unbounded queue

### Requirement: Native sessions and viewer ownership

Sessions SHALL support independent operations and reconnect. A bounded owning handoff SHALL permit provisional lookup. The viewer SHALL reject stale generations and retain the accepted prefix separately from committed pages.

#### Scenario: Interrupted page

- **WHEN** the same database resumes after partial acceptance
- **THEN** retry from the exclusive accepted position with remaining allowance, original clock and fixed bounds without advancing an unconfirmed watermark

#### Scenario: Lost continuity

- **WHEN** a tab closes, the UUID changes or a lower watermark is observed
- **THEN** stale callbacks cannot modify the replacement and invalid cache entries and coordinates are discarded

#### Scenario: Unconfirmed finish

- **WHEN** a final block is accepted but the page call does not succeed
- **THEN** retry from the last committed page boundary and preserve the previously confirmed incremental watermark

### Requirement: Independent viewer ranges

A logical query SHALL share immutable inputs and origin across two independent page operations. Store one contiguous index of ID and original UTC pairs per range. Keep history in retrieval order and arrivals in increasing ingestion ID order. Distinguish provisional and committed extents, unrequested history and known adjacency without inferring matches from ID differences.

#### Scenario: Concurrent delivery

- **WHEN** one range blocks or is cancelled after the origin arrives
- **THEN** the other can finish and retain its own status, position and allowance

#### Scenario: Gap resolution

- **WHEN** arrivals precede ascending historical exhaustion
- **THEN** show distinct ranges until exhaustion, while descending history adjoins arrivals at the newer edge

#### Scenario: Interrupted pages

- **WHEN** both streams reconnect to a continuous history
- **THEN** resume each accepted prefix independently, replay unconfirmed finishes and acknowledge U only on successful exhaustion including empty intervals

#### Scenario: Retention after delivery

- **WHEN** a selected body expires before it is fetched
- **THEN** its original time remains available in the index and lookup by database and ingestion ID can report a missing event

### Requirement: Ordered viewport retrieval

Only the latest viewport of a live query SHALL update the view. Assemble complete ordered results from hits and deduplicated misses. Split only explicit request size errors and terminate at one ID.

#### Scenario: Reordered responses

- **WHEN** a newer viewport completes before an older one
- **THEN** the older completion is obsolete and cannot evict newer data

#### Scenario: Mixed lookup

- **WHEN** duplicates, misses and retained events occur together
- **THEN** preserve every position, issue no call for a full hit and propagate admission failures without subdivision

### Requirement: Shared bounded bodies

Tabs SHALL share an entry and byte bounded cache of immutable events per established database history, separate from IDs and binary attachments.

#### Scenario: Retention and eviction

- **WHEN** a row expires or a large body bypasses the cache
- **THEN** existing references remain valid, uncached lookups can miss and the cache retains no permanent negative entry

#### Scenario: Continuity lost

- **WHEN** identity changes, the watermark rewinds or a restore is known
- **THEN** invalidate old cache and selection generations and reject stale completions

### Requirement: Commit and refresh scheduling

The publisher SHALL wake the loop directly with bounded coalescing and no periodic sampling. The interactive viewer SHALL coalesce changes per logical query through the latest observed committed watermark. The first pending advance starts a one-shot delay. Successive automatic incremental starts SHALL be separated by at least the configured interval, defaulting to 500 ms. Server publication, native RPC sessions and Python clients SHALL remain independent of viewer timing.

#### Scenario: Commit burst

- **WHEN** commits race wakeup consumption or a blocked observer
- **THEN** the latest committed state remains observable without waiting for delivery on the writer

#### Scenario: Viewer pacing

- **WHEN** more changes arrive during a pending interval
- **THEN** preserve U, allow only one active increment and retain subsequent demand without an idle timer or delaying explicit refresh

#### Scenario: Sustained notifications

- **WHEN** further advances arrive before the first deadline or during a refresh, including before its first response
- **THEN** keep the first deadline fixed and allow the next automatic start no earlier than one interval after the actual previous automatic start, even if that start was late

#### Scenario: Interactive work and idle periods

- **WHEN** an automatic refresh is deferred
- **THEN** manual refresh, initial execution, history, explicit continuation, viewport and inspection reads, attachment ranges, validation and search bypass the delay
- **AND** after exhaustion covers all observations there is no pending timer

### Requirement: Concurrent viewport controller

The native adapter SHALL aggregate independently complete event calls into a partially ready viewport. It SHALL deduplicate pending demand per tab, bound work and accept only current identities from the established history and query.

#### Scenario: Overlapping tabs

- **WHEN** tabs share an identical pending batch and one closes
- **THEN** preserve the other consumer and deliver immutable shared references without copying event data

#### Scenario: Stale response

- **WHEN** a query, connection, database history or visible range changes during a request
- **THEN** discard incompatible work and never overwrite current presentation with obsolete results

#### Scenario: Aggregate size refusal

- **WHEN** a multi-position request receives an explicit request size limit
- **THEN** subdivide only refused demand down to single positions, treating admission, single oversize, database and connection failures as terminal until explicit retry or changed demand

### Requirement: Preview across asynchronous turns

The viewport controller SHALL suppress new automatic event calls throughout preview, including retries and completion pumps. Navigation timing SHALL remain independent of database observation and page progress.

#### Scenario: Delayed shared flight

- **WHEN** one consumer previews while a second still needs an existing request
- **THEN** preserve the second delivery without updating obsolete rows or starting a new call for the previewing tab

#### Scenario: Replacement or suspension

- **WHEN** a query or database generation changes, a tab suspends or closes
- **THEN** cancel its pending settlement and invalidate obsolete dispatch
