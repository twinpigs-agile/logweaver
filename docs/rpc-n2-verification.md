# N2 verification of the embedded native query service

**Historical scope.** [N2.1](rpc-n21-verification.md) replaced the shared cursor, per-tab cache and timer-based publication described below. [N2.2](rpc-n22-verification.md) changed the index and reader interface.

**Scope.** [ADR 0025](adr/0025-single-process-daemon.md) keeps collection,
persistence and optional RPC in one process. N2 exercised that process
and a separate deterministic component harness. Only cooperating IPv4
loopback peers and synthetic local data were tested. This is experimental.
The [protocol](rpc-protocol.md) describes lifetimes, error handling,
shutdown, budget arithmetic and schema evolution. The [N1 measurements](rpc-prototype-verification.md)
remain historical.

## Implementation and N1 review

| Observation in N1 | N2 change and verification boundary |
| --- | --- |
| Server, schema and conversion belonged to the test programs | [Shared targets](../cmake/RpcTests.cmake) generate the schema once. The common library owns conversion, session and viewer code. The server adds workers and KJ services. The [daemon host](../src/daemon/queryservice.cpp) owns the service thread. |
| Sequential connections, no cross-client fairness | One KJ loop accepts multiple connections. A shared pool rotates nonempty FIFO queues after each job. Each native chunk yields a turn. The deterministic order test gets 1, 2, 1, 2. A long job still occupies one reader. |
| Fixture access to SQLite, uncertain cancellation and recovery | [Native executor](../src/query/sqliteexecutor.hpp) exposes internal cancellation and idle checks. Each worker owns its connection. It drains statements and transactions before returning owned results. Failures can retire a reader. |
| Queue depth missed completed responses | Per-connection and global reservations cover admission, work and delivery. A bulk result carries a Delivery capability to keep the charge alive. Separate peers exercise both limits. See [accounting](rpc-protocol.md#scheduling-and-resource-lifetime). |
| Per-subscriber state polling | One publisher per writer generation, initial state from the database, direct post-commit publication, one outstanding callback per observer. A single test bridge still samples external fixture writes in the legacy harness. |
| Four MiB response budget could hide a legitimate row | A distinct 12 MiB individual allowance, preflight and exact rounded checks extend coverage. [Larger records](rpc-protocol.md#individual-event-boundary) can still require a future protocol decision. |
| Manual continuations and no viewer owner | [Session](../src/rpc/session.hpp) owns communication. [Tab](../src/rpc/viewer.hpp) owns coordinates, cache, provisional prefix and generation. A one-block handoff allows backpressure independently of rendering. |
| First visible lookup used comparison IDs | The timed receiver copies actual IDs before requesting both visible ranges. Native results only check equality. |
| Single measurements, limited distributions and bindings | Seeded case order, alternating comparisons, initial and repeated trials, server process metrics, delayed consumers, writer and real daemon runs plus an optional Python probe. Allocator attribution, mixed versions and macOS remain open. |

No changes to the logging ABI, mapped format v8, SQLite v5, ingestion order,
retention semantics or WeaveQL syntax. Original record identity is the
storage UUID and counter. The viewer uses database UUID and ingestion ID.
The original event time and offset survive retrieval independently of
the fixed query clock.

## Reproduction

Use the [N1 dependency instructions](rpc-prototype-verification.md#reproducing-the-build)
for matching Cap’n Proto C++ and KJ 1.6.1 tools and libraries. Use the
project SQLite and GoogleTest dependencies. With a configured toolchain,
run the following from the repository root, substituting the build and
package directories. Run Python without optimization so assertions execute.
Use Python 3.9 or later with sqlite3 supporting STRICT tables (SQLite
3.37 or later) for Rpc.Daemon. The default Windows Python 3.10.2 linked
SQLite 3.35.5 and could not inspect this database. CTest used Windows
Python 3.14.7 and Linux Python 3.12.3. Set Python3_EXECUTABLE explicitly
when necessary. The optional binding experiment uses no Python SQL.

```sh
cmake -S . -B "$B" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
  -DLOGWEAVER_BUILD_DAEMON=ON -DLOGWEAVER_BUILD_SQLITE_QUERY=ON \
  -DLOGWEAVER_BUILD_RPC=ON -DLOGWEAVER_BUILD_RPC_TESTS=ON \
  -DCapnProto_DIR="$PACKAGE"
cmake --build "$B"
ctest --test-dir "$B" --output-on-failure
python3 scripts/rpc_daemon.py "$B/logweaverd" "$B/logweaver-rpc-application" "$B/logweaver-rpc-viewer" 40
"$B/logweaver_rpc_tests" --gtest_filter=Sessions.CommittedStateAndWriterProgress
python3 scripts/rpc_fixture.py "$B/logweaver-rpc-test-server" "$B/logweaver-rpc-test-client" --series
```

The two RPC options default off. The test option adds the fixture variant
with LOGWEAVER_RPC_TESTING. The real daemon links the ordinary variant.
The application process links only the logging client. For a local trial
use the [configuration example](../examples/logweaverd.conf), set
`enabled=1` under `[rpc]` and run `logweaverd --foreground`. Read the
actual 127.0.0.1 port from diagnostics each time the service starts.
There is no authentication or authorization. Other local users could
read the data. Use an isolated home and synthetic events.

## Completed regression matrix

| Environment | Build | Passed / total CTest | Failed | Skipped |
| --- | --- | ---: | ---: | ---: |
| Windows x64 MinGW GCC 15.2 | Debug | 534 / 534 | 0 | 0 |
| Windows x64 MinGW GCC 15.2 | Release | 534 / 534 | 0 | 0 |
| Windows x86 MSVC 19.51 | Release | 534 / 534 | 0 | 0 |
| WSL2 Ubuntu 24.04 x64 GCC 13.3 | Debug | 539 / 539 | 0 | 0 |
| Same Linux | Release | 539 / 539 | 0 | 0 |
| Same Linux | Debug ASan | 539 / 539 | 0 | 0 |
| Same Linux | Debug UBSan | 539 / 539 | 0 | 0 |
| Windows x86 MSVC portable client | Release | 310 / 310 | 0 | 0 |

The seven full builds include SQLite 3.53.4 and three CTest entries for
RPC. Rpc.ConversionAndWorkers groups eight GoogleTests. Rpc.Loopback
and Rpc.Daemon exercise separate processes. The portable configuration
omits daemon, SQLite query and RPC. The counts are test invocations,
including repetitions across platforms. Two intermediate runs used an
older viewer with the extended timing script and failed on field count.
The table uses rebuilt matching binaries and complete reruns. After
further test and diagnostic refinements, reran the affected DaemonTest
and Rpc groups in all seven full configurations. These additional runs
passed 24/24 per build (168/168), counted separately from the matrix.

Separately built Release client-only targets on Windows and Linux, the
Windows daemon with RPC off and CapnProto discovery disabled, and Linux
RPC libraries without tests or daemon. On Windows the RPC-free daemon
also ran with enabled=1, diagnosed the unavailable service, persisted
eight of eight synthetic seed events and stopped normally. The extended
[configuration tests](../tests/daemon/test_daemon.cpp) cover defaults,
explicit enablement, invalid values, duplicates and rejected address
and port settings. Python
interoperability runs separately. No new compiler diagnostics found in
the final build logs. Sanitizers cover the instrumented project targets,
with external Release dependencies. No macOS, native Linux host outside
WSL, MSVC x64 or mixed-version interoperability claim.

## Functional evidence

| Cases | Exercise and result |
| --- | --- |
| A–E | [Sessions](../tests/rpc/multi.cpp) start and shut down the server, connect multiple readers and run independent queries, lookups and ranges on the same and separate connections while a receiver is gated. |
| F–H | Small limits force connection, input, nested parameter, page, observer, pending-job and retained-byte refusals. Two queued ordinary requests are dropped and skipped. A separate admitted client advances. |
| I–K | SqlCancellationAndFairness gates a running scan inside SQLite. The client drops the RPC promise and the server releases the active page before the gate opens. The progress hook observes cancellation. A waiting peer and the original client succeed with one reader opened and zero replacements. A thrown job separately exercises replacement. [Loopback](../tests/rpc/client.cpp) retains delayed, rejected and cancelled push and finish cases, drainage and late database errors. |
| L–N | A fast subscription registers concurrently with commits. A stalled subscriber sees 3000, then 4024 upon release. Failed callbacks, explicit unsubscribe, release and shutdown clean up. A forced failed store leaves both database and published state unchanged. A later commit advances both while the only SQL worker is gated. |
| O–R | InterruptResumeAndReplace retains 1, 2, 3 provisionally, reconnects, continues past retention gaps with history 100 and fixed time and offset, then acknowledges 116 only after exhaustion. A later increment reaches 117. Covers replacement, close, delayed handoff, cache eviction and a different server UUID. For rewind, the test closes the server, rolls back the synthetic database contents to an earlier watermark under the same UUID and reconnects to a new listener. |
| S–T | DeliveryBudgetsAndLargeEvents tests a 5 MiB configured single-event boundary including schema overhead, one extra byte, excessive native length, aggregate failure and retained response release. Simultaneous ranges and event lists preserve missing and duplicate positions. Extreme numeric settings are rejected on both architectures. |
| U–V | Shutdown with no clients, active SQL, queued jobs, delayed deliveries, observations and a reconnect state read after abrupt socket loss releases workers, connections, subscriptions and charges. Writer progress and actual daemon experiments follow below. |
| W–X | Optional Python run and dependency isolation are recorded separately. |

A matching UUID and nondecreasing watermark cannot establish continuity
after a restore that has already caught up. Explicitly invalidate the
tab on known restore. Retention alone does not change the published pair.
A lookup after selection can return a missing slot.

## Python interoperability

On Windows x64, CPython 3.10.2 with isolated pycapnp 2.3.0 ran
`python scripts/rpc_python.py SERVER CAPNP_INCLUDE` against the Release
test server with its runtime on PATH. [The probe](../scripts/rpc_python.py)
loads the shared schema, reads state, validates, observes and unsubscribes,
receives ordered IDs 1, 2 and 4 through 33, fetches events including a
missing position, and reads binary data. It checks UUID halves, embedded
zeros, unknown offset and local signed, unsigned and nullable values.

With push suspended, getState completed and no second callback ran.
Release yielded eight pushes in total before drain, two more and finish.
The rejected push raised a remote KjException. Cancelling the asyncio
task raised CancelledError. Both traces ended at the first push. Server
totals were 26 pushes issued, three drains, one finish and two aborted
pages. Queued sends and executed handlers differ. This matches the tested
C++ ordering and failure behavior without establishing binding guarantees.

On this binding adding `await stream.wait_closed()` immediately after
`client.close()` and `stream.close()` in the probe produced AttributeError
for a missing `_PyAsyncIoStreamProtocol.closed_future`. The probe closes
both explicitly and waits for the server process off the event loop.
No SDK or dependency on Python in the normal daemon was introduced.

## Ingestion independence

### Persistence fixture

Three Linux Release repetitions per mode used the real snapshot and
store code, a separate writer thread, 3,000 existing rows and 128
transactions of eight events. Each run checked all 1,024 new record
identities, database integrity and the final published watermark 4,024.
The writer interval includes ring preparation, validation, database
checks and WAL sampling. Store includes COMMIT and publication. Results
are medians across runs, including medians of the per-run store percentiles
and mean publication cost. The last column measures the last publication
to the fast callback, with only one such sample per run.

| Work | Events/s | Store p50 ms | Store p95 ms | Publish µs | Final notification ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Writer alone | 1,979 | 3.628 | 5.943 | 0.452 | — |
| One history plus increment and lookups | 1,972 | 3.742 | 4.390 | 0.283 | 0.683 |
| Two histories plus increment and lookups | 2,030 | 3.673 | 4.644 | 0.296 | 0.669 |
| Both page slots blocked and observer delayed | 1,911 | 3.718 | 5.838 | 0.334 | 5.787 |

Delayed throughput was about 3.4% below the baseline median. The ranges
overlap (1,876–2,121 alone and 1,678–2,001 delayed). The largest single
store took 43.05 ms during ordinary activity. No database failure was
observed. All runs reached 4,148,872 WAL bytes and returned busy flag
zero from a passive checkpoint after the run. These samples do not
exclude contention, scheduling effects or transient checkpoint delays.

With two suspended 64-ID consumers and a two-push fence the server
reserved 27,136 bytes including the delayed observer before writing.
After thousands of competing event and range lookups had completed it
returned to 31,232 bytes including the second 4,096-byte subscription.
Both indexes still held just 64 accepted IDs. The observer received the
newest state after release. The separate admission test checks stable
charges across repeated validation calls. Retained bulk responses also
refused additional work until release. These checks concern application
charges and accepted IDs. The allocator and transport can retain more.

### Real daemon

[The driver](../scripts/rpc_daemon.py) creates a fresh home, 8 MiB ring,
4,210 seed writes, a 20 ms collector interval and one-day retention.
It first runs without a listener, then forces database initialization
failure and recovery in a different directory. The normal directory
must catch up with those records before fixing the next history boundary.
The driver ages seed rows while closed and checks removal, integrity,
identity, CRC, event time and nullable original offset against SQLite.
[The viewer](../tests/rpc/daemonclient.cpp) checks process and thread
IDs, severity, tag, clock relation and attachment metadata. It verifies
the four binary bytes via a separate range and waits through daemon stop.

```mermaid
sequenceDiagram
    participant App
    participant Ring
    participant Daemon
    participant SQLite
    participant RPC
    participant Viewer
    App->>Ring: Public write
    Daemon->>Ring: Acquire snapshot
    Daemon->>SQLite: Store and commit
    Daemon->>RPC: Publish committed pair
    RPC-->>Viewer: Latest watermark
    Viewer->>RPC: Increment using confirmed lower bound
    RPC->>SQLite: Read bounded identifier chunks
    RPC-->>Viewer: IDs and completion
    Viewer->>RPC: Fetch accepted IDs
    RPC-->>Viewer: Events and attachment metadata
    Viewer->>RPC: Read binary range
```

An extra Linux Debug repetition exposed a fixture race. The viewer
sometimes included the preceding mode's records during database catch-up.
The driver now waits for all of them before starting that viewer. It
also separates stop-command output from sample rows. The affected test
then passed three consecutive runs on each of the seven RPC builds.

The following Linux Release run used 40 calls per application separated
by 31 ms sleeps. After explicit initialization both endpoints timestamped
the public call and viewer work with the same host steady clock. Idle had
one application. Ordinary added a simultaneous history per increment.
Concurrent used two applications, a blocked observer, four extra clients
holding all 16 page slots and a verified refusal. The first new watermark
arrived during saturation. Cancelling a call and reconnecting one client
left 12 pages blocked while increments ran. The stop request used the
actual daemon control mechanism.

Values are median / nearest-rank p95 per event. The end point is owned
event decoding, before attachment content. App uses microseconds, other
columns use milliseconds. Capture estimates the difference between the
persisted receipt and occurrence UTC clocks. It can include clock error.
Notice measures from call entry through notification, including collection
and persistence. Select and decode measure the two subsequent operations.

| Mode | n | App µs | Capture ms | Notice ms | Select ms | Decode ms | End to end ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Idle | 40 | 9.82 / 11.36 | 11.48 / 19.43 | 16.74 / 25.05 | 0.447 / 0.553 | 0.259 / 0.323 | 18.60 / 26.67 |
| Ordinary | 40 | 9.79 / 28.65 | 10.62 / 19.77 | 15.59 / 24.98 | 0.456 / 0.586 | 0.260 / 0.319 | 17.43 / 26.96 |
| Concurrent | 80 | 9.12 / 20.97 | 11.20 / 20.86 | 15.65 / 26.18 | 0.446 / 0.547 | 0.262 / 0.357 | 17.58 / 28.15 |

The collection interval accounts for much of the delay. Waiting between
passes, scheduling and work during a pass can take longer than 20 ms.
The estimates overlap. Observers coalesce and multiple events can share
one selection or decode. The viewer also waits for loop dispatch. No
isolated snapshot duration or exact COMMIT time was instrumented in
the normal daemon. The writer measurements above cover those stages in
a different workload. No timing code was added to ordinary logging.

## Selection and delivery measurements

Linux Release under WSL2, loopback, one fresh server and one separate
client process per case. [The driver](../scripts/rpc_fixture.py)
shuffles 31 cases with seed 2027. Each uses a fresh synthetic database,
one initial trial and five subsequent trials. Native-first and RPC-first
alternate. Tables report warm medians and selected maxima. These samples
cannot justify p99 estimates. OS caches were left intact. Connection
setup includes address parsing, connection and local bootstrap. It precedes
the trials and excludes server launch and database population. First use
can still include lazy initialization. The native comparison times an
analyzed query across 8,192-ID chunks with its own executor, including
index construction. RPC also parses the text, executes and transfers IDs.
The server fixture admits two live pages per connection.

Short messages contain 48 bytes. Mixed messages use 80 bytes, 1,024
every tenth row and 8,192 every 200th row. Row two contains an embedded
zero in both sets. The first row carries a 1 MiB attachment. Mixed-2
uses two outstanding pushes per fence. Other cases use eight.

[The timed viewer](../tests/rpc/client.cpp) starts a separate query,
copies the received block, holds its handler, requests the first 100
IDs from that block and retains the decoded events. It issues another
100-ID request before releasing the handler and also reads an attachment
range. A separate continuation timestamps page success. The standalone
selection, interactive page and simultaneous two-client run are distinct
measurements. The two-client column measures completion of both pages.

| Rows | Mix | Block | Native ms | RPC ms median and max | M IDs per s | Visible 100 ms | Page ms | Two clients ms | RSS MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 10000 | mixed | 256 | 1.82 | 2.99 / 3.28 | 3.34 | 2.32 | 3.84 | 2.99 | 13.60 |
| 10000 | mixed | 1000 | 1.80 | 2.46 / 2.51 | 4.06 | 2.39 | 3.23 | 2.47 | 16.59 |
| 10000 | mixed | 4096 | 1.88 | 2.29 / 2.57 | 4.36 | 2.48 | 2.65 | 2.52 | 13.79 |
| 10000 | mixed | 16384 | 1.86 | 2.38 / 3.00 | 4.20 | 2.93 | 3.08 | 2.53 | 13.68 |
| 10000 | mixed | 65536 | 1.84 | 2.39 / 2.51 | 4.18 | 2.83 | 2.98 | 2.49 | 13.97 |
| 10000 | short | 256 | 1.85 | 2.90 / 3.07 | 3.45 | 2.43 | 3.85 | 2.93 | 13.60 |
| 10000 | short | 1000 | 1.88 | 2.55 / 2.70 | 3.92 | 2.40 | 3.27 | 2.63 | 15.18 |
| 10000 | short | 4096 | 1.78 | 2.30 / 2.36 | 4.34 | 2.41 | 2.57 | 2.48 | 13.60 |
| 10000 | short | 16384 | 1.90 | 2.46 / 2.91 | 4.07 | 2.94 | 3.08 | 3.03 | 13.60 |
| 10000 | short | 65536 | 1.84 | 2.34 / 2.46 | 4.28 | 2.90 | 3.04 | 2.66 | 13.64 |
| 100000 | mixed | 256 | 17.56 | 27.55 / 28.57 | 3.63 | 2.43 | 28.67 | 27.62 | 19.36 |
| 100000 | mixed | 1000 | 19.24 | 23.84 / 23.90 | 4.19 | 2.68 | 23.79 | 24.60 | 20.30 |
| 100000 | mixed | 4096 | 17.71 | 19.77 / 20.01 | 5.06 | 2.60 | 20.17 | 20.02 | 18.20 |
| 100000 | mixed | 16384 | 17.94 | 19.04 / 19.41 | 5.25 | 4.14 | 19.18 | 19.09 | 19.96 |
| 100000 | mixed | 65536 | 17.79 | 19.39 / 19.90 | 5.16 | 13.84 | 19.84 | 19.69 | 20.72 |
| 100000 | mixed-2 | 4096 | 18.29 | 22.60 / 24.23 | 4.43 | 2.55 | 23.40 | 23.05 | 18.09 |
| 100000 | short | 256 | 18.06 | 27.59 / 27.96 | 3.62 | 2.43 | 28.59 | 27.56 | 19.38 |
| 100000 | short | 1000 | 17.56 | 21.66 / 22.06 | 4.62 | 2.48 | 22.91 | 22.39 | 20.07 |
| 100000 | short | 4096 | 17.39 | 20.51 / 21.04 | 4.87 | 2.52 | 19.50 | 20.16 | 19.39 |
| 100000 | short | 16384 | 18.24 | 20.62 / 20.95 | 4.85 | 4.26 | 20.43 | 20.14 | 19.47 |
| 100000 | short | 65536 | 17.68 | 19.73 / 20.02 | 5.07 | 13.87 | 19.54 | 19.66 | 19.22 |
| 1000000 | mixed | 256 | 179.34 | 284.94 / 359.18 | 3.51 | 2.97 | 286.82 | 285.07 | 21.27 |
| 1000000 | mixed | 1000 | 185.06 | 225.12 / 241.13 | 4.44 | 2.78 | 227.91 | 227.70 | 21.69 |
| 1000000 | mixed | 4096 | 176.46 | 201.53 / 205.15 | 4.96 | 2.87 | 201.22 | 200.84 | 21.25 |
| 1000000 | mixed | 16384 | 176.28 | 200.16 / 204.65 | 5.00 | 4.66 | 200.27 | 198.24 | 21.40 |
| 1000000 | mixed | 65536 | 178.78 | 200.72 / 205.75 | 4.98 | 14.97 | 202.26 | 199.44 | 21.64 |
| 1000000 | short | 256 | 173.86 | 277.21 / 279.53 | 3.61 | 2.71 | 279.74 | 277.09 | 20.48 |
| 1000000 | short | 1000 | 177.04 | 216.69 / 218.46 | 4.61 | 2.84 | 219.78 | 222.79 | 20.98 |
| 1000000 | short | 4096 | 180.99 | 205.71 / 210.23 | 4.86 | 2.90 | 203.91 | 203.13 | 19.14 |
| 1000000 | short | 16384 | 189.58 | 204.12 / 208.79 | 4.90 | 4.68 | 206.04 | 202.78 | 17.68 |
| 1000000 | short | 65536 | 178.35 | 194.51 / 195.12 | 5.14 | 13.96 | 193.70 | 193.22 | 20.25 |

### Timing detail at 4,096 IDs per block

All times in ms. The initial standalone selection follows state requests. The next range is measured from its own request. Slow measures a state call and 100 events together while two receivers are gated. Cancel includes a replacement one-ID request with both page slots previously occupied. It measures restored admission and delivery, not the duration of a SQLite interrupt.

| Rows | Mix | Connect | Initial RPC | Callback | Accepted | First 100 median and max | Next 100 | Slow | Cancel |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 10000 | mixed | 8.90 | 7.51 | 1.74 | 1.75 | 2.48 / 2.58 | 0.75 | 0.89 | 0.38 |
| 10000 | short | 8.01 | 7.18 | 1.71 | 1.73 | 2.41 / 2.53 | 0.68 | 0.83 | 0.39 |
| 100000 | mixed | 7.81 | 26.85 | 1.87 | 1.89 | 2.60 / 2.81 | 0.74 | 0.98 | 0.44 |
| 100000 | mixed-2 | 8.17 | 31.70 | 1.80 | 1.81 | 2.55 / 4.17 | 0.77 | 0.92 | 0.43 |
| 100000 | short | 8.06 | 26.99 | 1.71 | 1.73 | 2.52 / 2.58 | 0.69 | 0.93 | 0.40 |
| 1000000 | mixed | 9.51 | 223.39 | 2.02 | 2.03 | 2.87 / 2.97 | 0.91 | 0.91 | 0.40 |
| 1000000 | short | 8.29 | 220.15 | 2.04 | 2.05 | 2.90 / 3.01 | 0.70 | 0.93 | 0.47 |

### Resource measurements at 4,096 IDs per block

State is the median of five 40-call means. TCP byte deltas use Linux TCP_INFO on the first socket for a standalone selection. Queue wait is cumulative enqueue-to-dispatch time divided by dispatched jobs over the complete case. CPU counts server user and system time divided by elapsed time after seeding including waits. One fully busy core represents 100%. RSS is the server high-water mark from getrusage and includes seeding. Peak is the largest concurrent reservation across all operations. Index is capacity in bytes of one standalone client result vector.

| Rows | Mix | State µs | Wait µs | CPU % | Peak bytes | Index bytes | TCP sent | TCP received | Drains |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 10000 | mixed | 197.55 | 31.18 | 62.60 | 29165504 | 131072 | 456 | 80664 | 0 |
| 10000 | short | 194.70 | 32.29 | 66.30 | 29165504 | 131072 | 456 | 80664 | 0 |
| 100000 | mixed | 193.14 | 32.73 | 97.82 | 29165504 | 1048576 | 2256 | 804344 | 90 |
| 100000 | mixed-2 | 202.43 | 34.38 | 86.69 | 28772288 | 1048576 | 2904 | 805352 | 366 |
| 100000 | short | 187.38 | 31.64 | 97.45 | 29165504 | 1048576 | 2256 | 804344 | 90 |
| 1000000 | mixed | 199.23 | 33.33 | 102.34 | 29165504 | 8388608 | 20040 | 8040792 | 900 |
| 1000000 | short | 195.43 | 33.27 | 101.14 | 29165504 | 8388608 | 20040 | 8040792 | 900 |

### Lookup, range and concurrent work

RPC lookup includes decoding and follows native lookup. These are the 100,000-row cases with 1,000 IDs per physical block. Flat and packed sizes are separate in-memory codec trials, excluding the RPC envelope.

| Mix | Events | Native ms | RPC ms median and max | TCP received B | Flat B | Packed B | Flat µs | Packed µs |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| short | 1 | 0.07 | 0.36 / 0.43 | 400 | 304 | 151 | 1.10 | 1.70 |
| short | 10 | 0.08 | 0.30 / 0.31 | 2736 | 2640 | 1370 | 1.70 | 4.99 |
| short | 50 | 0.24 | 0.47 / 0.57 | 13472 | 13376 | 7054 | 5.19 | 20.38 |
| short | 100 | 0.42 | 0.69 / 0.77 | 27096 | 27040 | 14217 | 9.99 | 40.46 |
| short | 500 | 1.29 | 1.70 / 1.78 | 136120 | 136112 | 72904 | 47.75 | 216.97 |
| short | 1000 | 2.27 | 2.91 / 3.22 | 272200 | 272104 | 147532 | 101.99 | 495.67 |
| mixed | 1 | 0.08 | 0.38 / 0.40 | 432 | 336 | 183 | 1.29 | 2.19 |
| mixed | 10 | 0.09 | 0.32 / 0.37 | 3968 | 3872 | 2604 | 2.19 | 5.37 |
| mixed | 50 | 0.25 | 0.48 / 0.56 | 19816 | 19720 | 13364 | 6.36 | 24.14 |
| mixed | 100 | 0.47 | 0.90 / 1.06 | 39776 | 39712 | 26867 | 11.63 | 47.89 |
| mixed | 500 | 1.55 | 1.90 / 2.02 | 213640 | 213616 | 150564 | 52.06 | 305.73 |
| mixed | 1000 | 2.50 | 3.34 / 3.81 | 434408 | 434312 | 310127 | 249.79 | 746.30 |

Four sequential 256 KiB ranges read a 1 MiB attachment. Concurrent rates use two full simultaneous selections divided by their joint time at block size 1,000.

| Rows | Mix | Attachment MiB per s | One connection M IDs per s | Two connections M IDs per s |
| --- | ---: | ---: | ---: | ---: |
| 10000 | mixed | 400.57 | 7.68 | 8.08 |
| 10000 | short | 376.11 | 7.74 | 7.61 |
| 100000 | mixed | 347.37 | 8.39 | 8.13 |
| 100000 | short | 387.70 | 8.90 | 8.93 |
| 1000000 | mixed | 412.06 | 8.58 | 8.78 |
| 1000000 | short | 430.21 | 8.88 | 8.98 |

## Interpretation and remaining decisions

- For one million mixed events, 4,096 per block delivered 4.96 million
  IDs/s with 100 visible records in 2.87 ms. At 65,536 per block the rate
  was similar while visibility took 14.97 ms. At 256, selection fell to
  3.51 million IDs/s. Keep 4,096 as the working default.
- For 100,000 mixed events the shorter fence increased drains across the
  case from 90 to 366 and reduced peak charges by 393,216 bytes. Median
  standalone time rose from 19.77 to 22.60 ms. Keep eight for now. Packing
  reduced synthetic byte counts but added codec work. The wire stays unpacked.
- The server peaked at 13.6–21.7 MiB RSS across cases. The million-ID
  client vector alone had 8 MiB capacity. Other client vectors used for
  validation are outside server measurements. Reservations can exceed
  measured memory because the single-row allowance is charged in advance.
  They cannot bound process RSS. SQL caches, transport and segment overhead
  and transient encoding need independent profiling.
- N1 reported 180.06 ms native and 201.31 ms RPC for a million IDs
  and block 4,096. N2 short warm medians were 180.99 and 205.71 ms.
  At 100,000 and block 1,000 N1 saw 20.59 and 27.96 ms versus 17.56
  and 21.66 ms here. N1 used single measurements. Neither change
  establishes a speedup or a regression. N1's 2.54 ms visible lookup
  bypassed ID acceptance. The corrected measurement was 2.48 ms in
  the latter N2 case.
- Round-robin admission does not provide a latency guarantee. SQLite
  progress checks cannot preempt blocking I/O. Encoding still runs on
  KJ. The single process shares CPU, storage and failure domain.
  Listener retry is implemented but a real bind failure on an ephemeral
  port was not forced. Database retry and saturation were exercised.
  No hot file replacement while handles remain open was tested.

**Suggested N3 work.** Profile allocations, large conversion stalls and
long-duration contention. Decide how to retrieve rows beyond the single
budget. Verify macOS, restore workflows, stable diagnostics, binding
versions and schema evolution. Before considering a non-loopback endpoint,
separately design and review peer identity, authorization, transport
security, deployment and operating limits. These are open proposals.

## Changed files

Paths relative to the repository root, grouped by status before commit.
The seven old fixture paths moved into src/rpc with changes.

| Status | Path |
| --- | --- |
| Removed | `tests/rpc/convert.cpp` |
| Removed | `tests/rpc/convert.hpp` |
| Removed | `tests/rpc/reader.capnp` |
| Removed | `tests/rpc/service.cpp` |
| Removed | `tests/rpc/service.hpp` |
| Removed | `tests/rpc/worker.cpp` |
| Removed | `tests/rpc/worker.hpp` |
| Modified | `CMakeLists.txt` |
| Modified | `README.md` |
| Modified | `cmake/RpcTests.cmake` |
| Modified | `docs/README.md` |
| Modified | `docs/adr/README.md` |
| Modified | `docs/rpc-protocol.md` |
| Modified | `docs/rpc-prototype-verification.md` |
| Modified | `docs/viewer-design.md` |
| Modified | `docs/viewer-navigation.md` |
| Modified | `examples/logweaverd.conf` |
| Modified | `openspec/specs/configuration/spec.md` |
| Modified | `openspec/specs/daemon-hosting/spec.md` |
| Modified | `openspec/specs/local-query-rpc/spec.md` |
| Modified | `scripts/check_bundles.py` |
| Modified | `scripts/rpc_fixture.py` |
| Modified | `src/daemon/application.cpp` |
| Modified | `src/daemon/daemonconfig.cpp` |
| Modified | `src/daemon/daemonconfig.hpp` |
| Modified | `src/daemon/sqlitedatabase.cpp` |
| Modified | `src/daemon/sqlitedatabase.hpp` |
| Modified | `src/query/sqliteexecutor.cpp` |
| Modified | `src/query/sqliteexecutor.hpp` |
| Modified | `tests/daemon/test_daemon.cpp` |
| Modified | `tests/rpc/client.cpp` |
| Modified | `tests/rpc/server.cpp` |
| Modified | `tests/rpc/unit.cpp` |
| Added | `docs/adr/0025-single-process-daemon.md` |
| Added | `docs/rpc-n2-verification.md` |
| Added | `openspec/changes/archive/2027-01-01-share-native-query-rpc/.openspec.yaml` |
| Added | `openspec/changes/archive/2027-01-01-share-native-query-rpc/design.md` |
| Added | `openspec/changes/archive/2027-01-01-share-native-query-rpc/proposal.md` |
| Added | `openspec/changes/archive/2027-01-01-share-native-query-rpc/specs/configuration/spec.md` |
| Added | `openspec/changes/archive/2027-01-01-share-native-query-rpc/specs/daemon-hosting/spec.md` |
| Added | `openspec/changes/archive/2027-01-01-share-native-query-rpc/specs/local-query-rpc/spec.md` |
| Added | `openspec/changes/archive/2027-01-01-share-native-query-rpc/tasks.md` |
| Added | `scripts/rpc_daemon.py` |
| Added | `scripts/rpc_python.py` |
| Added | `src/daemon/queryservice.cpp` |
| Added | `src/daemon/queryservice.hpp` |
| Added | `src/rpc/convert.cpp` |
| Added | `src/rpc/convert.hpp` |
| Added | `src/rpc/reader.capnp` |
| Added | `src/rpc/service.cpp` |
| Added | `src/rpc/service.hpp` |
| Added | `src/rpc/session.cpp` |
| Added | `src/rpc/session.hpp` |
| Added | `src/rpc/viewer.cpp` |
| Added | `src/rpc/viewer.hpp` |
| Added | `src/rpc/worker.cpp` |
| Added | `src/rpc/worker.hpp` |
| Added | `tests/rpc/application.cpp` |
| Added | `tests/rpc/daemonclient.cpp` |
| Added | `tests/rpc/multi.cpp` |
