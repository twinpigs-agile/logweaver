# Local query RPC protocol

N1 tests native viewer communication under [ADR 0023](adr/0023-local-capnp-rpc.md)
and [ADR 0024](adr/0024-client-owned-rpc-pages.md). The [OpenSpec contract](../openspec/specs/local-query-rpc/spec.md)
covers cooperating test programs. See [verification](rpc-prototype-verification.md)
for the tested release, costs and limitations.

## Endpoint and capabilities

The [fixture](../scripts/rpc_fixture.py) creates a private temporary directory.
The [server](../tests/rpc/server.cpp) creates a fresh synthetic SQLite v5
database in a new subdirectory, binds `127.0.0.1` with port zero and prints
the assigned port on its stdout pipe. The [client](../tests/rpc/client.cpp)
uses that port on the same literal address. Only test setup, native
comparisons and simulated inserts or retention access the fixture directly.
There is no discovery, custom framing, request ID or production listener.
The endpoint has no access controls. Use only in an isolated test environment.

A two-party connection bootstraps one LogReader for one database. Calls
use ordinary RPC promises and capability arguments. A future bootstrap
could distribute narrower capabilities without changing the reader.
The functional run accepts three connections in sequence and the performance
run accepts one per server. Each connection gets a new pool and reader.

## Interfaces

The [shared schema](../tests/rpc/reader.capnp) is authoritative. Its file
ID is `0xc3af8fa82057cd9b`. The C++ namespace is `logweaver::impl::rpc::wire`.

```capnp
interface QueryReceiver {
  push @0 (block :QueryBlock) -> stream;
  finish @1 (block :QueryBlock, status :Status) -> () $Cxx.allowCancellation;
  drain @2 () -> () $Cxx.allowCancellation;
}
interface DatabaseObserver { changed @0 (state :DatabaseState) -> (); }
interface Subscription { unsubscribe @0 () -> (); }
interface LogReader $Cxx.allowCancellation {
  query @0 (request :QueryRequest, receiver :QueryReceiver) -> (result :Outcome);
  getEvents @1 (ids :List(Int64)) -> (result :EventsResult);
  readAttachment @2 (request :Range) -> (result :AttachmentResult);
  validate @3 (request :Input) -> (result :Outcome);
  getState @4 () -> (state :DatabaseState, error :Error);
  observe @5 (observer :DatabaseObserver) -> (subscription :Subscription);
}
```

## Inputs and execution coordinates

[Conversion](../tests/rpc/convert.cpp) copies values before dispatch.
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
| QueryBlock, Status | List of signed 64-bit ingestion IDs and optional Start. Only finish carries exhausted or morePages. |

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
            R->>C: push(IDs, Start on first block)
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
The [service](../tests/rpc/service.cpp) splits or combines native chunks,
stops at the logical boundary and puts final IDs in finish when available.
An empty or single-block page calls finish directly with Start. Only the
first block has Start, including when a final block has no IDs.

A handler fulfills its promise after copying IDs to owned storage. A posted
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
or cancellation. [Workers](../tests/rpc/worker.cpp) skip abandoned jobs.
A per-job SQLite progress callback checks cancellation and shutdown every
1,000 VM instructions. A short operation can finish normally first.
Cancellation cannot preempt arbitrary native work or a blocked I/O call.
The worker clears the hook, checks autocommit and absence of statements,
and discards unneeded results. Closing a connection tears down capabilities
before pool shutdown joins workers.

## Observation and bounds

Each Subscription starts a state read on registration. Its task waits
for the current changed call to resolve, then schedules another read after
10 ms. Only changed UUID/watermark pairs are sent. Reading current state
again covers updates during registration or a delayed callback, coalesces
intermediate watermarks and retries temporary read failures. The viewer
issues its own increments. Unsubscribe, capability destruction, callback
failure and disconnect stop delivery. An already issued callback may run.

| Resource | N1 setting |
| --- | --- |
| Worker threads and pending queue per connection | 3 independent readers, 24 queued jobs |
| Active query pages | 2 in the test server, configurable default 6 |
| Native work per page | One outstanding read or one chunk, up to 8,192 IDs, 5 in functional tests |
| RPC assembly and pushes | One block of 1–65,536 IDs, normally 1,000, 3 in functional tests. At most 8 pending pushes before an ordinary fence. |
| Event lookup | 1,000 positions, 1 MiB native aggregate with individual-event exception, 4 MiB schema budget |
| Attachment | 256 KiB per call |
| Observers | 16 active per reader, one pending changed call each |

The [configuration](../tests/rpc/worker.hpp) bounds application work.
The KJ thread owns capabilities, generated readers and builders, timers
and delivery. A synchronized queue and cross-thread fulfillers hand off
owning C++ values. Only one worker at a time touches a page's native
selection. Connections stay on their worker threads. No SQL transaction
waits on the receiver. These bounds exclude client index growth, KJ
internal buffers, SQLite caches and arbitrary concurrent input. They
are insufficient to specify a production memory ceiling.

## Evolution

Keep the schema ID, existing ordinals, discriminants, units and defaults.
Append fields with backward-compatible defaults and new methods with new
ordinals. Check unknown enum and union arms before adoption. A changed
meaning needs a distinct field or interface. Pin the current native
diagnostic numbers for N1. Define independent stable mappings and exercise
old/new peers before changing native enums. Reverify streaming guarantees
and cancellation on dependency upgrades. No public logging ABI, v8 storage
or SQLite v5 layout depends on this schema.
