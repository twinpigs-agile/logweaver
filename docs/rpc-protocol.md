# Local query RPC protocol

The [single-process daemon](adr/0025-single-process-daemon.md) can host the
native service under [ADR 0023](adr/0023-local-capnp-rpc.md) and
[ADR 0024](adr/0024-client-owned-rpc-pages.md). See the
[local RPC contract](../openspec/specs/local-query-rpc/spec.md) and
[N2 verification](rpc-n2-verification.md), [N2.1 results](rpc-n21-verification.md)
and [N2.2 measurements](rpc-n22-verification.md).

## Endpoint and lifecycle

Only a daemon built with LOGWEAVER_BUILD_RPC and explicitly configured
with `[rpc]` and `enabled=1` starts the experimental service. The only
other accepted value is 0, the default. No address or port setting exists.
The [host](../src/daemon/queryservice.cpp) binds literal 127.0.0.1 on an
OS-assigned port and reports it to the existing diagnostic destination.
Foreground tests read this line from stderr. The service offers no
authentication, confidentiality or access control. Use isolated synthetic
data. Loopback alone cannot establish the caller's identity.

```mermaid
flowchart LR
    A[Logging applications] --> S[Local mapped rings]
    subgraph logweaverd
        C[Collector and retention] --> W[SQLite writer]
        W -->|After commit| P[Latest state]
        P --> K[KJ event loop]
        K -->|Fair dispatch| Q[Read workers]
        Q -->|Owned results| K
    end
    S --> C
    W --> DB[(SQLite WAL)]
    DB --> Q
    V[Viewer sessions] <-->|Two-party RPC| K
```

RPC starts independently of collection readiness. The application owns
the writer and collector. Each successful database open supplies a fresh
publisher initialized from committed state. A writer disconnect removes
the current generation, including after an ambiguous commit. A condition
variable waits for availability. After binding, the service checks the
generation and arms a cross-thread signal under the same lock. The KJ
thread waits for either that signal or listener failure. Stop, offline and
replacement wake the service directly. It retires stale listeners and
connections, cancels jobs and joins readers before starting a replacement.
Only failure recovery uses a timed wait, interrupted by stop or replacement.
The endpoint can change. A reader assumes stable file identity while open.
Close all connections before administrative file replacement. Reopening
after a failure resamples committed state even with an unchanged UUID.

Unsupported builds diagnose an explicit request and continue collecting.
Thread startup or initial state failure is reported through daemon
diagnostics. A state initialization failure can recover at the next
database open. A thread creation failure requires restart. Listener
startup or accept-loop failure is reported once per outage and retried
after about one second on the service thread. Port zero avoids a fixed
port conflict. A broken connection ends its own work. The host signals
shutdown on the application thread. Cancel admission, deliveries and
subscriptions, discard queued jobs, signal the progress checks and join
workers before destroying the event loop. No final ingestion pass or
client acknowledgment is required. An uninterruptible OS call can delay
joining. All threads share the process failure domain.

The [component fixture](../scripts/rpc_fixture.py) also hosts the same
server independently. It passes ports through its local fixture and uses
only fresh synthetic databases. Its external writer explicitly reads state
after each commit to trigger a test-only publication hook. Disconnects
signal fixture completion. The daemon publishes directly. No custom framing,
application request IDs or discovery protocol is used.

## Interfaces

The [shared schema](../src/rpc/reader.capnp) is authoritative. Its file
ID is `0xc3af8fa82057cd9b`. The C++ namespace is `logweaver::impl::rpc::wire`.

```capnp
struct EventIndexEntry { ingestionId @0 :Int64; utcNs @1 :Int64; }
struct QueryBlock { start @0 :Start; entries @1 :List(EventIndexEntry); }
interface QueryReceiver {
  push @0 (block :QueryBlock) -> stream;
  finish @1 (block :QueryBlock, status :Status) -> () $Cxx.allowCancellation;
  drain @2 () -> () $Cxx.allowCancellation;
}
interface DatabaseObserver { changed @0 (state :DatabaseState) -> (); }
interface Subscription { unsubscribe @0 () -> (); }
interface Delivery {}
interface LogReader @0xdcfd1a4b310d5454 $Cxx.allowCancellation {
  query @0 (request :QueryRequest, receiver :QueryReceiver) -> (result :Outcome);
  getEvents @1 (ids :List(Int64)) -> (result :EventsResult, delivery :Delivery);
  readAttachment @2 (request :Range) -> (result :AttachmentResult, delivery :Delivery);
  validate @3 (request :Input) -> (result :Outcome);
  getState @4 () -> (state :DatabaseState, error :Error);
  observe @5 (observer :DatabaseObserver) -> (subscription :Subscription);
}
```

## Inputs and execution coordinates

[Conversion](../src/rpc/convert.cpp) copies values before dispatch.
The [native execution contract](weaveql-query-execution.md) governs
selection, parameters, lookahead, retention and calendar arithmetic.

| Schema | Meaning in C++ |
| --- | --- |
| Uuid, DatabaseState | Unsigned high and low halves of Uuid, plus the signed last ingestion ID for this database. No string or host struct layout. |
| Input | Program and optionally a navigation expression as UTF-8 Text, plus Parameter entries. Test pointer presence for omitted navigation. |
| Parameter, Type | Case-insensitive Text name, mandatory recursive ResultType with nullability and scalar, tuple or list shape. The element type survives an empty list. |
| Value | Explicit null, scalar or recursive literal tuple/list. Missing value means no binding supplied. Empty text, binary and lists retain their own union arms. |
| Scalar, Date | Boolean, Int64, Float64, distinct text and binary Data, Uuid, Int64 timestamp, duration and time of day in nanoseconds, calendar year/month/day and UInt8 severity. |
| Start | Initial database UUID and ingestion horizon H in history, original Unix nanoseconds T for `$NOW`, signed fixed UTC offset O in minutes and incremental upper bound U when applicable. |
| Position, Coordinates | Optional exclusive ID in a pointer, resolved Start, acknowledged lower bound L and remaining logical allowance for a retry. |
| QueryBlock, Status | Optional Start and an inline list of signed ingestion ID and original UTC nanosecond pairs. Only finish carries exhausted or morePages. |

`validate` runs `analyze_text` and, when present, `analyze_navigation`
against declarations only. It performs no event selection. `query`
also uses `bind_parameters` and the native analyzed program or search.
`$NOW` stays implicit. The conversion guard permits nesting through
depth 24, subject to the native type rules and Cap’n Proto traversal limits.

The caller saves the exact program, applicable navigation predicate,
immutable parameters, origin, direction, limit and last accepted position.
A stateless reader cannot detect a caller rewriting its own saved values.

| QueryRequest arm | Native request and next action |
| --- | --- |
| initial | InitialRequest with page limit, direction and O in −1439…1439. Capture UUID, H and T once. |
| history | HistoryRequest with that origin and optional exclusive anchor P. Search forward above P or backward below P through H. A limit of one implements directional search. |
| increment | IncrementRequest with L initially H, then the last acknowledged U. Capture U now. Scan (L,U] in ascending ingestion order, including arrivals with earlier occurrence times. |
| retryHistory | Continuation with HistoricalPage, H, direction, position and remaining count. Replay the saved page start or resume after accepted IDs. |
| retryIncrement | Continuation with IncrementalPage, original L and U, optional exclusive position and remaining count. Keep U even when newer rows arrive. |

After morePages, only the caller may start another page. Use the last
delivered ID as exclusive position and a fresh page allowance. For an
unfinished increment keep the interval fixed using retryIncrement.
Advance L to U only after accepting successful exhaustion, even when no
row matched. Replaying a resolved start can repeat rows. Without a first
block there is no new origin to resume. A fresh initial call resamples T.

Recheck `getState` on reconnect. A foreign origin produces mismatch.
Key the cache by `(database_id, ingestion_id)` and keep bare ID and range
requests on the matching connection. A known restore, a rewound watermark
or uncertain continuity also invalidates cached state. Copies can share
a UUID. A horizon excludes new arrivals while retention can still remove
rows or change nested results. See [ADR 0022](adr/0022-persistent-database-identity.md).

## One logical page

```mermaid
sequenceDiagram
    participant V as Viewer
    participant R as Reader on KJ
    participant W as SQLite worker
    participant C as Per-call receiver
    V->>R: query(input, coordinates, receiver)
    loop Until this page ends
        R->>W: Native request or next continuation
        W-->>R: Owned QueryChunk after transaction ends
        opt Full nonfinal block
            R->>C: push(entries, Start on first block)
            C->>C: Accept into owned storage
        end
        opt Eight pushes issued
            R->>C: drain()
            C-->>R: Earlier handlers resolved
        end
    end
    R->>C: finish(final block, status)
    C-->>R: Accepted
    R-->>V: Outcome.ok
```

Each invocation gets a fresh receiver. Native more_in_page is internal.
The [service](../src/rpc/service.cpp) splits or combines native chunks,
stops at the logical boundary and puts final entries in finish when available.
An empty or single-block page calls finish directly with Start. Only the
first block has Start, including when a final block has no entries.

A handler fulfills its promise after copying entries to owned storage. A posted
UI action alone cannot acknowledge acceptance. Rendering may follow later.
Streaming send readiness regulates bytes. An ordinary drain every eight
pushes on the same capability bounds the number of pending pushes. It
carries no credits or page state. An ordinary finish follows all earlier
handlers and its reply gates query success. Independent receivers can run
while another is suspended.

## Complete events and attachments

`getEvents` maps EventBatch to one EventsResult. Success has exactly one
Slot per input position including duplicates, empty input and explicit
missing slots. A present Event maps the full RetrievedEvent. Original
identity is storage UUID plus counter. The record includes ingestion ID,
CRC, ring, received time, time base, monotonic and event time, hostname,
process, PID, TID, severity, tag, message, attachment format and byte
count. Offset.unknown differs from Offset.minutes(0). No computed local
time or attachment bytes travel in a slot. Data preserves byte lengths
and embedded zeros. Copy fields before releasing the response.

The native budget charges shared event payloads according to the executor
contract. A second check counts the schema words for EventsResult, the
composite-list tag, each Slot, repeated Event, Uuid, Offset and every
8-byte-rounded Data field before constructing the list. Even shared
native duplicates are serialized separately. This budget excludes segment
tables, far pointers, the RPC envelope and TCP overhead. An oversized
individual native event may pass if it fits the communication budget.
A limit error contains no partial list. Reduce the list or adjust the
prototype budget if a single record cannot fit.

`readAttachment` takes Range with an ingestion ID and unsigned byte offset
and length. AttachmentResult contains either an error or an Attachment
with total size, returned offset and Data. Native bounds cap the request
and permit a short last chunk and an empty read at the end. Request the
next range explicitly. A missing row differs from an empty attachment.

## Errors and cancellation

| Outcome | Representation |
| --- | --- |
| Invalid syntax, semantics, parameter binding | Error with syntax, semantic or binding category. Preserve native numeric code, message, half-open UTF-8 byte span, line and column when supplied. Navigation diagnostics set navigation. Syntax may carry expected text. |
| SQL generation failure, invalid request or continuation, foreign database | unsupported, coordinates or mismatch |
| Request, queue, resource or response limit | limit with explanatory message |
| Absent event in batch | Slot.missing |
| Missing attachment row or invalid range | missing or range |
| Other execution error | database |
| Dropped call | Local cancellation. The cancelled category is reserved. A dropped promise receives no reply. |
| Broken connection or failed callback | Rejected KJ promise, no successful page |

Query and validation use Outcome. EventsResult and AttachmentResult have
error arms. For getState check hasError before reading state. Observer
capacity refusal is an RPC exception. On late native failure drain any
outstanding pushes and return Outcome.error without finish. A failed
callback can itself reject this fence. Treat every prefix as provisional
until the original query succeeds. Ignore stale callbacks and keep their
storage alive through release. The client can retry from saved coordinates.

Dropping a pending call allows Cap’n Proto to cancel server work under
`$Cxx.allowCancellation`. Already sent callbacks may still execute.
The owning page and pending promises release their resources on completion
or cancellation. [Workers](../src/rpc/worker.cpp) skip abandoned jobs.
A per-job SQLite progress callback checks cancellation and shutdown every
1,000 VM instructions. A short operation can finish normally first.
Cancellation cannot preempt arbitrary native work or a blocked I/O call.
The worker clears the hook, checks autocommit and absence of statements,
and discards unneeded results. Closing a connection tears down capabilities
before pool shutdown joins workers.

## Observation and bounds

A single slot holds the latest committed UUID and watermark. The
[writer](../src/daemon/sqlitedatabase.cpp) invokes a nonthrowing internal
callback after a successful COMMIT that advanced the watermark. It copies
one pair under a short mutex and takes any armed KJ cross-thread
fulfiller. It signals outside the lock. The writer never calls a subscriber.
A publisher serves one server generation. While a wake is pending, further
commits replace only the pair. On wake the service reads the latest pair
and resolves a shared signal. Under the same mutex as publication it
compares the consumed pair and arms the next wait. An intervening change
returns an immediately ready promise. Shutdown cancels the task and
detaches the waiter. Idle publication requires no timer.

Registration sends the last observed committed pair. A publication
racing registration is visible when the pending signal runs. After each acknowledged
changed call the subscription compares against the latest pair before
waiting on the next signal. Both actions run on the same loop, closing
the check/register race. One pending call per subscriber can coalesce any
number of updates. Release, unsubscribe, rejection or disconnect stops
delivery. Retention without a watermark change produces no signal. An
event may disappear before its data or attachment is fetched.

### Scheduling and resource lifetime

The [configuration](../src/rpc/worker.hpp) sets the following defaults.
The test programs can use smaller limits to exercise boundaries.

| Resource | Per connection or operation | Shared server |
| --- | --- | --- |
| Connections | One reader capability each | 16 connections |
| Live pages | 4 | 16 |
| Ordinary operations | 12 | 48 |
| Pending jobs | 12 | 48 plus 3 workers |
| Subscriptions | 8 | 64 |
| Delivery reservations | 64 MiB | 256 MiB |
| Native entries / block / push fence | 8,192 / 4,096 / 8 | Physical block maximum 65,536 |
| Input | 1 MiB schema size, 128 parameters, 4,096 type and literal nodes | Depth 24 before native semantic checks |
| Event lookup | 1,000 positions, 1 MiB native multiple-event data | 4 MiB response, 12 MiB individual exception |
| Attachment | 256 KiB per range | Subject to ordinary limits |

The KJ thread owns capabilities, timers and message data. Each SQLite
thread opens a read-only executor on demand. Dispatch takes the oldest
job from the next nonempty connection, moving its remaining queue to the
back. Each page submits only one native chunk at a time. No scheduler
lock covers execution or delivery. Once admitted, a client gets a turn
among active lanes. This is fairness by jobs, not by CPU time. Admission
can fail before a turn, and expensive SQL can occupy all workers.
Job exceptions return errors. Initialization is retried on demand.
Unavailable or incompatible readers, unexpected exceptions and failed
idle checks discard that connection. A clean reader can be reused after
cancellation. Excess connections close, observer overcommit rejects the
call and ordinary resource failures return structured limit errors.

One loop admits work against both budgets. Atomic releases allow a cancelled
worker to outlive its page slot. Jobs and pending responses retain shared
reservations. A bulk success appends an empty Delivery capability at result
ordinal 1. The exported capability keeps the reservation through the
lifetime of the reply, including when the caller has yet to read it.
Releasing the response and any extracted capability, or closing the
connection, releases this hold. This is a lifetime token, with no methods,
request ID or credit exchange. The native session decodes owned data and
drops the wire reply. Holding a capability deliberately can reduce future
capacity. Bulk result fields and method ordinals are unchanged.

Reservations use 64-bit arithmetic and checked remaining capacity. They
cover the following application data estimates.

- Query input costs four times its schema bytes plus 512 bytes per
  parameter node. A page adds 8 KiB plus 16 bytes per index entry.
  Reserve one native chunk, one pending block and two payload copies
  (encoded and transport) for each push in the window and the final
  block. The conservative formula is
  `8192 + 16 * (native + block * (1 + 2 * (pushes + 1)))`.
  Defaults add 1,384,448 bytes before input. Pool construction caps
  native entries at 1,048,576, block entries at 65,536 and pushes at
  1,024 before 64-bit multiplication. Admission checks both remaining
  budgets even on 32-bit builds. This estimate excludes allocator and
  network stack overhead.
- Ordinary work adds 4 KiB. Event retrieval reserves the applicable
  native budget, two serialized budgets and 128 bytes per position.
  A single ID reserves the large allowance even for a small message.
  This can limit concurrent single-ID requests. Reservation does not
  allocate the allowance. Attachment work reserves three copies of the
  capped range. A subscription reserves 4 KiB.
- These are enforced admission charges. SQLite buffers, caches and
  transient conversions, generated plans, transport queues, segments,
  capabilities, allocator overhead and client indexes can add memory.
  No process RSS ceiling follows from the counters.

### Individual event boundary

A [v8 record](../src/ringbuffer/record.hpp) has a 103-byte header,
four unsigned 16-bit byte lengths (host, process, tag and format),
a 32-bit message length and a separate 32-bit attachment length.
The five non-attachment fields could describe 4,295,229,435 bytes
together. The actual record must fit its ring and the entire mapping
must satisfy the [local extent limit](../src/platform/storageextent.hpp),
at most 2,147,483,647 bytes on conventional x86. SQLite binds with
64-bit lengths, but the tested SQLite libraries report MAX_LENGTH of
1,000,000,000 bytes. The runtime length limit also applies to the
encoded row including other columns, attachment and encoding overhead.
There is no fixed maximum message length independent of the other fields.

Cap’n Proto 1.6.1 Data has a 29-bit length (536,870,911 bytes maximum).
The default reader traversal budget is 8,388,608 words, or 64 MiB,
and repeated traversal counts. Configured response and range ceilings
cannot exceed 16 MiB here. The normal **single** limit is 12 MiB of
schema words including metadata and rounding, not 12 MiB of message text.
The native bounded lookup checks text lengths before copying. Conversion
then verifies the exact schema charge described above. A single byte
beyond a word-aligned boundary can require a whole extra word. SQLite
may still materialize the row internally. The native standalone executor
retains its existing individual-event policy.

Larger persisted events can be inaccessible by RPC. Raising all budgets
would increase memory pressure, especially in 32-bit processes, without
solving the Data limit. A future decision could add ranged access to
large text fields or define a lower ingestion contract. Neither change
is part of N2.

## Native session and viewer

**Current headless API.** The [future desktop](viewer-architecture.md)
will run this API on its KJ worker. Compatible windows in a process can
share sessions. Independent processes connect as separate clients within
the [existing limits](#scheduling-and-resource-lifetime). Window routing
and immutable presentation snapshots stay inside the viewer. The prospective
[administration workflow](query-optimization.md) is outside this protocol.

[Session](../src/rpc/session.hpp) owns the loopback connection on the
calling KJ thread. Connect and reconnect acquire state synchronously at
the outer wait scope. Other methods return cancellable promises. Close
cancels pending work and releases the link. The observation promise
owns a subscription. Receivers decode owning values. A local cancellation
scope invalidates delayed callbacks when their operation goes away.

[Tab](../src/rpc/viewer.hpp) owns the immutable input, direction, limit
and offset. Pass the state returned by connect to reconnect on every tab
before reuse. Each operation captures the generation weakly. Replacement
or close invalidates earlier handlers. Accepted entries are available for
visible lookup before commitment. The optional Handoff holds one owned
block. The consumer may take it on another thread, waking the waiting
handler without waiting for rendering. Without a handoff, acceptance
into the index suffices. Only the KJ thread accesses the tab itself. Close is terminal.
Use a new tab for subsequent work.

On interruption after pushes, preserve the provisional prefix and retry
with its actual last ID and remaining allowance. If the final callback
arrived without confirmed success, discard that provisional page and
replay from the saved page boundary. An unresolved increment without an
upper bound must start again from the last confirmed acknowledgment.
An unresolved initial request needs another initial call. A fresh page
after morePages preserves U. Only successful incremental exhaustion
advances the confirmed watermark, including on an empty result.

### Independent progress

[ADR 0026](adr/0026-viewer-selections-and-cache.md) separates the two
page operations. Use initial to establish H and L. Then history and
increment can run together. Wait or cancel by range. Retry only the
interrupted range. Each owns its entry vector, allowance, provisional suffix,
finish status and generation. Replacement invalidates both operations.
A new historical page continues from its own last accepted boundary.
An increment preserves U through every continuation, then starts the next
interval from confirmed L. The original NOW, fixed offset and bindings
stay unchanged. See [range ordering](viewer-navigation.md#materialized-ranges).

Feed committed observations to `notify`. The first unprocessed advance
sets a one-shot deadline. Further advances raise the target without
postponing it. The configurable interval defaults to 500 ms. It also
sets the minimum spacing between automatic incremental starts for this
query. Measure from the actual start, even if the caller woke late.
A newer watermark received before the first block can exceed the U that
block reports. Keep that demand without reusing the expired deadline.

Arm one timer for `refreshDue()` and recheck after completion. No timer
is needed with no demand, an active incremental page or a pending
continuation. Resume interrupted operations explicitly. An immediate
manual refresh bypasses the delay while respecting the single active
increment. Initial queries, history, explicit continuation, viewport
and inspection reads, attachment ranges, validation and search remain
independent. No server, native session or Python client inherits the
viewer delay.

### Viewports and cache

Pass one EventCache to cooperating tabs on the same KJ thread. A tab
without an injected cache gets a private one. Reconnect each tab with
the actual state before use. A continuous reconnect preserves bodies.
A UUID change, lower watermark or explicit restore replaces the shared
history token. Other tabs then fail valid() until rebound. A copied UUID
with an equal or higher watermark still requires external knowledge of
a restore. Use separate caches for independent histories.

The original Tab::visible and Tab::lookup operations retain their
single-result behavior. Visible rows resolve to a snapshot of IDs. A request token and the
history token determine current() even if another viewport starts after
completion. Recheck immediately before displaying. Page progress alone
does not replace the viewport. An obsolete response cannot populate or
evict bodies. Each request deduplicates IDs, fetches misses in groups of
at most 1,000 and restores all positions including missing rows. Concurrent
views may independently fetch a shared miss. No persistent negative entry
is created.

Only a limit with native request_limit code (2) can split a list in half.
Position and encoded-size refusals now carry this existing code alongside
native payload-size failures. Older generic limit errors, capacity failures
and individual oversize errors propagate. A group of n distinct misses
has at most 2n minus 1 calls. Each call has its own snapshot. A failure
returns no partial viewport. The wire layout is unchanged.

The LRU defaults to 4,096 entries and 32 MiB. Charge sizeof(RetrievedEvent),
the five text byte lengths, the ID, shared pointer and eight pointer widths
for estimated container and ownership overhead. Oversized entries bypass
retention. This accounting excludes allocator slack, active request data,
materialized entries and external owners after eviction. Bodies are immutable
shared values. Their presence cannot prove that SQLite still has the row.
An attachment can report missing even while an inspection window retains
the event. Binary attachment bytes never enter this cache.

### Asynchronous chronological demand

[ADR 0029](adr/0029-viewport-prefetch.md) adds an independent
[viewport controller](viewer-prefetch.md) per tab. It uses Session::events
for each atomic getEvents call. Several useful calls may complete in any
order. Deduplicate in-flight IDs locally and share identical pending
batches on the same connection and cache. Recheck history, connection,
request ticket and current membership before accepting bodies. The
controller can update some cells while other calls remain outstanding.
The future GUI reads snapshot cells only and must never issue an RPC from painting.
[Preview and settling](viewer-prefetch.md#preview-and-settling) keep
automatic body demand suppressed across event-loop turns. Dropping
the previewing branch preserves another tab's live consumer. Neither
database observation nor lightweight selection waits for settlement.

## Evolution

[ADR 0027](adr/0027-event-index-timestamps.md) requires original event
time even when it is zero. The [Cap’n Proto evolution rules](https://capnproto.org/language#evolving-your-protocol)
allow a primitive list to be read as structs with that primitive first.
A legacy block could therefore supply default zero for missing times.
N2.2 keeps the file ID and method ordinals but explicitly changes the
LogReader interface ID. Old and new RPC calls fail dispatch in either
direction. Upgrade the client, daemon and Python schema together.
There is no standalone block interchange or alternate list.
See [compatibility and measurements](rpc-n22-verification.md).

Keep the schema ID, existing ordinals, discriminants, units and defaults.
Append fields with backward-compatible defaults and new methods with new
ordinals. Check unknown enum and union arms before adoption. A changed
meaning needs a distinct field or interface. Pin the current native
diagnostic numbers for N2. Define independent stable mappings and exercise
old/new peers before changing native enums. Reverify streaming guarantees
and cancellation on dependency upgrades. No public logging ABI, v8 storage
or SQLite v5 layout depends on this schema.
