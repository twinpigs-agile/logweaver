# N2.1 viewer and publication verification

This report records the ID-only N2.1 baseline. See [N2.2](rpc-n22-verification.md)
for the subsequent entry layout and RPC compatibility change.

[ADR 0026](adr/0026-viewer-selections-and-cache.md) records the viewer
ownership decision. [ADR 0025](adr/0025-single-process-daemon.md) still
governs the host. The [protocol](rpc-protocol.md) specifies operational
limits. The [viewer design](viewer-design.md) and [navigation model](viewer-navigation.md)
distinguish the headless implementation from future interactions.

## Findings and corrections

N2 set a permanent incremental flag, reused the history position and
appended arrivals to a vector that could still have unrequested history.
It also cleared the viewport cache on completion of any request for the
current tab. Query identity could not distinguish two such requests.

[Tab](../src/rpc/viewer.cpp) now shares a fixed query context across two
page states. A weak logical owner separates replaced queries. Each range
has its own promise, generation, allowance, finish and committed boundary.
The first block can establish the origin before history commits. A blocked
handoff affects one page. Successful exhaustion alone confirms an increment.
After an interrupted push retry from the actual last accepted ID. Replay
the page if an unconfirmed finish was received. Closing the query cancels
both. The caller controls page scheduling.

Each viewport snapshots its requested IDs. Only a current request can
publish its result. Tabs explicitly share a history-scoped LRU. Its
defaults allow 4,096 bodies and 32 MiB of estimated charges. This fits
many short-message screens while limiting large payload retention.
The index is independent of the LRU. Other owners can hold evicted events.
A known restore invalidates the shared generation even with a matching
UUID. A continuous reconnect can reuse the cache.

The Cap’n Proto schema and ordinals are unchanged. The existing limit
code distinguishes a smaller-list request from admission pressure.
A subdivided viewport preserves order, duplicates and missing slots
across several complete calls. This does not guarantee one read snapshot
across the calls. Concurrent requests reuse completed bodies but can
independently fetch overlapping misses.

## Deterministic coverage

[Viewer and publication tests](../tests/rpc/viewer.cpp) and the
[extended session tests](../tests/rpc/multi.cpp) use actual native
sessions, temporary SQLite databases and OS-assigned IPv4 loopback ports.
The gates control callback and SQL progress. Timing measurements have
no performance thresholds in CTest.

| Cases | Observed checks |
| --- | --- |
| A–F | IndependentPagesAndRefresh starts an increment with history paused at three IDs, pauses an incremental finish while history succeeds, preserves H=18 and U=26, then reaches 28. All 28 positions are contiguous only after the last historical page. InterruptResumeAndReplace continues history at ID 26 after acknowledging 117. |
| G–I | DescendingSparseAndEmpty receives 12, 9, 7, 6 across deletion and filtering. An empty interval advances L to 15. The newer edge joins 16 and 17 immediately. The anchor for 9 moves from index 2 to 6. |
| J–O | Independent cancellation, two interrupted prefixes, simultaneous reconnect, removal of IDs 11, 12, 33 and 34, arrivals beyond U, replay, whole-query cancellation, replacement and closure. Both interrupted ranges retain five of eight positions to request. |
| P–Q | OutOfOrderViewports holds a 500-ID SQL lookup while a newer overlapping pair completes. The older response is obsolete. With a two-entry cache both newer bodies survive. Unchanged viewport delivery survives page progress. Replacement invalidates its request. |
| R–W | SharedOwnershipAndRetention checks pointer equality across tabs, no RPC on hits, LRU order, byte and entry ceilings, oversized bypass, external ownership, retained data after deletion, missing attachment, repeated misses and duplicate positions. |
| X–Y | SplitOnlySizeFailures observes seven calls for four distinct IDs under tight count and byte limits, one terminal oversized call and a capacity refusal without splitting. The existing large-event test covers the encoded boundary. |
| Z | Real reconnect to a rewound database and to another UUID, explicit same-UUID restore, shared cache expiry and obsolete pending lookups. |

## Publication and shutdown

The [publisher](../src/rpc/service.cpp) exchanges one state and one
cross-thread wake. CoalescedWakeAndRearm leaves KJ busy through 20
writer commits. One wake covers the burst. Another commit between
snapshot and rearming requires a second wake. The responsive observer
reaches 25. The delayed one moves from 4 directly to 25. A waiting loop
then receives 26, a repeated publication creates no further wake and
shutdown releases a pending publication. The N2 writer test also registers
an observer while the writer is running. Rollback leaves the watermark
unchanged.

WriterGenerationAndServiceStop exercises the [real host](../src/daemon/queryservice.cpp)
through activation, replacement, offline and online transitions, active
stop and idle destruction. Direct signals interrupt online waits.
A condition variable handles offline waiting and the interruptible
one-second failure backoff. Listener failure joins the same asynchronous
wait. An actual OS listener failure was not forced. The full daemon
integration still exercises database recovery, ingestion, retention,
multiple applications, blocked clients and shutdown.

SustainedAutomaticRefresh uses a synthetic clock and 20 notifications
100 ms apart. Starts at 500, 1,000, 1,500 and 2,000 ms each cover five
commits. Each attempt one millisecond early fails. After exhaustion,
a repeated watermark and an hour of idle time produce no work.
IndependentPagesAndRefresh also exercises immediate manual refresh
and continuation while preserving the active upper bound.

NotificationBeforeFirstResponse pauses a SQLite scan while two further
commits reach the viewer. With an 80 ms interval the first automatic
start runs late at 120 ms. The first response confirms 2,001. The next
start is refused at 199 ms, succeeds at 200 ms and confirms 2,003.
Previously the pending demand could reuse the expired 80 ms deadline.

### Idle observation

Compared the N2 and N2.1 Linux Release daemons under WSL2 in separate
temporary homes with RPC enabled and a 60,000 ms collection interval.
After startup and a 300 ms settling period, sampled voluntary context
switches per thread in /proc over three seconds without clients.
The N2 RPC thread recorded 1,694 and the other four threads zero.
All five recorded zero in N2.1. The former 2 ms publication and 5 ms
generation checks correspond to nominal rates of 500 and 200 timer
expirations per second. Timers can overlap. Context switches are a
proxy. They cannot establish hardware wakeup counts or guarantee zero CPU use.
The collector and unrelated maintenance retain their own schedules.

## Focused Linux Release measurements

Using the N2 build configuration, build the optional
`logweaver-rpc-viewer-bench` target and run it without arguments.
[The fixture](../tests/rpc/measure.cpp) uses a new temporary SQLite
database with one million 48-byte messages, real IPv4 loopback and
the native client and server in one process. A separate writer publishes
each committed increment. The two tabs share the default cache.
The following is the last standalone run after the regression matrix.
Times use steady_clock, medians and nearest-rank p95.

| Operation | Samples | Median µs | p95 µs |
| --- | ---: | ---: | ---: |
| One 128-ID increment through RPC and append | 100 | 291.54 | 372.22 |
| Post-commit publication to observer entry | 100 | 84.60 | 134.07 |
| 100 previously uncached bodies | 100 | 624.21 | 706.27 |
| Same 100 bodies in cache | 100 | 8.24 | 8.99 |
| 50 cached and 50 new | 100 | 383.50 | 474.04 |
| Another tab reusing the first viewport | 100 | 5.05 | 6.16 |
| Moving a 100-row viewport by ten rows | 500 | 216.76 | 263.85 |

Publication excludes SQLite work, viewer scheduling and rendering.
Explicit increments bypassed automatic pacing. Cold here
means absent from the viewer cache. The OS and SQLite can be warm.
The [N2 short-message baseline](rpc-n2-verification.md#lookup-range-and-concurrent-work)
was 690 µs for 100 rows at 100,000 events. This run includes cache
assembly, a larger database and different process placement. These
numbers establish scale rather than a controlled speed comparison.

The first 100,000 historical IDs took 23.20 ms. Closing the gap with
the last 100,000 took 20.08 ms including selection and delivery.
It preserved the arrivals array address. There is no physical merge.
100,000 alternating lookups across that boundary took 1.61 ms total.
The historical vector held 1,000,000 IDs in 8,196,608 allocated bytes.
The arrivals vector held 12,800 in 131,072 bytes. All 100 appends
preserved the historical array address. The final 91 happened after
the million historical IDs had materialized.

Of 400 cold, repeated, half-hit and cross-tab viewports, 200 required
no RPC. The 500 sliding requests required 500 calls, normally for ten
new bodies each. The cache stayed within both limits and ended at 4,096
entries and 1,744,896 charged bytes. A separate reference to ID 1 kept
its message alive after eviction. That event is outside this total.
The functional tests separately force byte eviction and oversized bypass.

## Regression matrix

The [N2 build instructions](rpc-n2-verification.md#reproduction) and
dependencies apply. All full configurations used the SQLite executor,
RPC server, client fixtures and actual daemon. Rpc.ConversionAndWorkers
grouped 16 GoogleTests in this initial matrix, including eight N2.1
additions. Counts below are invocations across builds.

| Build | CTest passed / total | Failed | Skipped |
| --- | ---: | ---: | ---: |
| Windows x64 MinGW Debug | 534 / 534 | 0 | 0 |
| Windows x64 MinGW Release | 534 / 534 | 0 | 0 |
| Windows x86 MSVC Release | 534 / 534 | 0 | 0 |
| WSL2 Linux x64 GCC Debug | 539 / 539 | 0 | 0 |
| Same Linux Release | 539 / 539 | 0 | 0 |
| Same Linux ASan | 539 / 539 | 0 | 0 |
| Same Linux UBSan | 539 / 539 | 0 | 0 |
| Windows x86 portable client | 310 / 310 | 0 | 0 |

After removing the legacy external-writer fixture's timers, reran all
three RPC entries on the five builds already tested at that point.
The other two full builds included those changes. Five further Linux
Release repetitions passed all eight new viewer and publication tests
each time. The optional Windows pycapnp probe passed validation,
notification, payload and callback checks. No compiler warnings were
observed in the captured matrix logs.

After the final 500 ms adjustment, all three RPC entries passed again
on each of the seven RPC builds above (21 of 21). Rpc.ConversionAndWorkers
now includes 18 GoogleTests. The three clock-based tests passed ten more
times each on Linux Release. The Windows Python probe also passed again.
The portable client does not build the viewer.

Windows and Linux client-only builds with RPC and SQLite disabled,
Windows daemon without RPC and Linux RPC libraries without daemon or
test dependencies built separately. These build checks reuse configured
directories. Dependencies were not rebuilt with sanitizer instrumentation.
No macOS or mixed-version run was performed.

The two ID vectors grow independently and are limited by local address
space. Checked subranges subtract the starting position before comparing
the count. Each page checks remaining allowance and vector capacity
before appending. The cache compares charges with remaining bytes.
The x86 suite uses smaller fixtures. The million-row experiment ran
only on x64. Measurements exclude allocator slack, retained external
references and GUI rendering. Ctrl-click destination and composition
remain undecided.
