# Bounded viewport caching and asynchronous prefetch (V0.1)

[ADR 0029](adr/0029-viewport-prefetch.md) adds a second level of
immutable body ownership. This is a headless C++20 component. It
includes no widget, background thread or painting implementation.

**Painting must never initiate event retrieval, even asynchronously,
and must never wait for RPC.** In the headless component use `index[row]`
and `controller.data().lookup(key)` on the serialized owner. The future
Qt renderer consumes only a previously delivered immutable snapshot. Lookup performs a bounded local
hash-table search and copies a key and at most one shared pointer.
It does not modify eviction priority, plan work, consult another tab,
allocate a window, execute SQL or call the transport. The timestamp
stays available in all five states.

| Cell state | Local presentation |
| --- | --- |
| unrequested | Body absent or queued |
| loading | An individual ticket owns demand |
| available | Immutable native body, including attachment metadata |
| missing | The successful lookup had an empty position |
| failed | Inspect the structured problem and show a placeholder |

## Components and ownership

- The [chronological index](viewer-index.md) still contains only 16-byte
  ID/time pairs and one fixed partition key. No body link is stored per row.
- [EventCache](../src/rpc/viewer.hpp) maintains the existing 4,096-entry,
  32 MiB shared LRU for a single established history. A hit promotes
  the reference. After eviction, another controller on this same cache
  can rediscover the body by complete key in an existing local cache.
  There is one registration per live controller and no per-ID registry.
  A snapshot held only by an inspector cannot be rediscovered this way.
- [ViewportCache](../src/viewer/viewport.hpp) belongs to one logical tab
  and holds nearby bodies independently. Store the same
  `shared_ptr<const RetrievedEvent>` in each cache and inspection window.
  An inspection consumer also needs the original history context if it
  subsequently requests attachments. Binary content never enters these
  caches. Expiration may leave a readable snapshot and a missing attachment.
- [ViewportController](../src/rpc/prefetch.cpp) is owned by Tab. Bind
  the tab to an established history before `openViewport`. Obtain a new
  controller after replacing or closing a query, losing continuity or
  opening a replacement controller. A reference to a destroyed controller
  is invalid. Keep the KJ context alive through destruction.

A typical owner uses the following sequence. The RPC adapter reads only
the materialized index supplied to an update. The caller retains the
index, selection and anchor.

```cpp
auto& controller = tab.openViewport();
controller.update(session, index, first, count);
auto current = controller.data().lookup(index[first]); // If count > 0.
auto dirty = controller.changes();                     // Changed visible keys.
```

For subsequent completions arm one `onChange()` waiter on the KJ loop
while there is outstanding work. Read the latest cells and drain changes
after a wakeup. Signals coalesce. An explicit viewport update marks its
visible range dirty. Completions mark individual cells. No unbounded
notification log accumulates. Check the latest generation when applying
a delayed UI handoff. Changes are keys, so a later insertion cannot
silently redirect an update to another event at the same row.

## Preview and settling

V0.1.1 implements the extension recorded in
[ADR 0030](adr/0030-viewport-preview.md). A deferred dispatch in V0.1
could merge calls made in one KJ turn. It still fetched intermediate
positions on separate turns. Now the planner stores explicit suppression
state until the interaction changes. The owner chooses the motion.

- `Motion::jump` immediately requests visible misses without prefetch.
- `Motion::preview` updates the range and keys and consults local, shared
  and compatible peer ownership. It dispatches no body calls and has no
  deadline. A held drag stays here indefinitely. Unrequested cells
  carry timestamps and no event pointer. An available empty message
  has a real immutable event.
- `Motion::rapid` previews and replaces the single monotonic deadline
  with now plus `ViewportLimits::settleDelay` (100 ms by default).
  Read `data().settleDue()` and arrange a single wakeup in the caller.
  At the wakeup call `settle(session, index, now)`. Early wakeups and
  stale selection tokens cannot activate retrieval. Read the current
  deadline again if a newer movement intervened.
- On release or explicit completion call
  `settle(session, index, now, true)`. A successful settlement consumes
  the pending preview and reconciles the latest range with the current
  index, visible first, then ordinary prefetch. Repeated settlement
  has no effect. Normal scrolling, initial display and Follow Tail
  bypass the delay. Explicit inspection uses independent lookup.
- After inserting or removing entries, resolve the anchor, clamp the
  range and update with `Motion::materialize`. Use this for resizing
  during preview as well. It changes neither suppression nor the
  existing deadline. Only rapid input postpones settlement. A caller
  that suspended a tab must explicitly activate its new view.

Entering preview drops this controller's active tickets and KJ branches,
including unsent visible work. A shared call continues for its remaining
consumers. Other completed compatible bodies can be reused at the next
update. Stale tickets cannot install data. The planner's `next`, the
adapter's pump and retry all honor persistent suppression. Suspend,
reconnect, replacement, history loss and closure retire pending deadlines.
A continuous reconnect may keep compatible cached bodies. Reapply the
current gesture explicitly after rebinding. Invalidate any GUI timer
callback before discarding a controller reference.

For Qt, store the current gesture separately from database notification
state. Send a preview update on press and each drag change. Use a
restartable one-shot only for rapid input, cancel it on a drag or
explicit action and use the latest selection and range at activation.
No event-loop sleeping, velocity estimation or periodic polling is
required. See [interaction timing](viewer-navigation.md#interaction-timing).

## Planning and eviction

The [planner](../src/viewer/viewport.cpp) accepts a half-open logical
range expressed as first and count. It validates against the current
index and rejects visible counts above the configured demand limit.
An empty range releases local demand. All distances use logical rows.
For [f, e), distance is zero inside, f − row above and row − e + 1
below. It never uses a time delta, numerical ID difference or physical
partition position.

| Default per active tab | Value |
| --- | ---: |
| Ordinary local entries / body bytes | 2,048 / 16 MiB |
| Additional visible entries / body bytes | 64 / 16 MiB |
| Screens above and below | 2 each |
| Visible plus planned positions | 1,024 |
| Concurrent batches / nonvisible subset | 3 / 1 |
| Outstanding positions across batches | 384 |
| Positions per visible / prefetch batch | 128 / 64 |
| Accepted native body payload per result | 13 MiB |

Visible misses are first. The nearest screen on either side is adjacent,
then remaining demand is speculative. Nonvisible demand is also clipped
to ordinary entry capacity. Defaults give 100 visible and up to 400
additional positions for a 100-row window. Boundaries simply truncate.
Set `screens` to zero for visible-only loading. With `directional` enabled,
motion shifts one screen of demand toward travel, giving 3 ahead and 1
behind. Infer movement from previous first row or pass it explicitly.
Pass `Motion::still` to rebalance and `Motion::jump` for visible-only
movement even with prefetch enabled. There is no idle timer. The 500 ms
automatic database refresh interval is independent of all these paths.

Capture a visible selection or center anchor before a committed index
mutation. Resolve it afterwards, clamp the new visible range and call
`update` again. Follow Tail aligns to the newest chronological edge.
Keys in the new neighborhood retain their bodies or pending tickets.
For extra retained bodies, `index.find` recovers positions logarithmically
and removes deleted keys. Clear or reset changes the index selection token
and invalidates old demand. Do not mix a stale index with a new history.
Historical completeness, provisional rollback and cursors stay with Tab.

On pressure sort bounded owners nearest first. Break ties by preferred
direction and chronological key. Admit each fitting body in order.
A large visible body that cannot fit may use the separate visible
allowance. A remaining visible refusal becomes `failed/pressure`.
A smaller subsequent row can still fit. Outside demand,
unowned state expires. Negative results and terminal errors remain
local to current demand. `retry` explicitly reopens failures and leaves
known missing rows alone. Retention does not invalidate an owned body,
delete an index row automatically or imply a database replacement.

### Recovering from local pressure

The regression first ran on V0.1. With 100 messages of 384 KiB each,
42 bodies fit each level of local retention, leaving 16 refused.
Shrinking to [84, 100) freed the entire additional allowance but
`next()` returned no request. The old test for a nonzero prior distance
missed rows that stayed visible.

A refused slot now keeps its known byte charge only while relevant.
During each update the controller replays the visible prefix in the
same chronological order as eviction, applying the same ordinary and
overflow entry and byte checks. Nonvisible owners may yield space.
Each affordable candidate reserves its estimated charge in this plan.
Consult shared and peer ownership first. Without a hit, reopen the
candidate only for active retrieval. Earlier visible survivors and
known pending charges count against later candidates. Actual admission
is rechecked on delivery. A permanently unaffordable body stays closed
and identical saturated updates emit no new requests. The corrected
regression loads all 16 previously refused rows without manual retry.
Admission errors, database errors, individual RPC oversize, missing rows
and disconnection are independent of this local calculation.

For K bounded cached entries, D demanded positions and N index rows,
reconciliation takes expected O(D + K log N) plus peer probes. Each
shared miss may check the other registered controllers. Trimming costs
O(K + D) without pressure and O((K + D) log(K + D)) under pressure.
No pass traverses all N positions. Keep active tabs few.

## Scheduling, failure and lifetime

The controller accepts multiple independent complete
[Session::events calls](rpc-protocol.md#asynchronous-chronological-demand).
The existing latest-only `Tab::lookup` and `Tab::visible` API remains
available for a single ordered result with duplicate and missing slots.

1. A demand slot has at most one ticket. On movement, keep overlapping
   requests and reclassify them by their most important remaining row.
   Release obsolete branches and reclaim speculative capacity for
   visible misses. There is one current plan, with no queue per move.
2. Yield once to the KJ loop before sending. Replacing an unsent request
   can suppress the call entirely. Identical ordered batches on the same
   cache and live connection share a forked completion. Closing one tab
   drops its branch. Partial cross-tab overlaps can still produce separate
   RPCs. Cancelling a sent call does not guarantee the server avoided work.
3. Query lifetime is tied to the owning Tab. A shared history token
   covers established database continuity. A separate connection token
   guards transport replacement. A viewport revision describes the latest
   plan. Ticket and key checks allow useful overlap across revisions.
   Only still-demanded results enter local or shared retention. A UUID
   change, rewind or known restore invalidates all registered controllers
   and the LRU. Rebind every affected tab. A continuous reconnect can
   retain bodies and resume demand with a fresh update.
4. Validate IDs, timestamps, order and response charge before admission.
   A refused multi-ID size group is split into two distinct groups.
   Refusals cannot recombine, so a fixed group of n needs at most 2n − 1
   calls. A refused singleton reports oversized. Only explicit native
   request-limit failures or the controller's own response size check
   cause splitting. Generic limits, database errors, cancellation,
   disconnect and invalid replies are separate terminal outcomes.
   Failed rows never trigger network activity from lookup.

`suspend()` cancels this tab's work and drops local bodies. The index,
selection and navigation position remain the caller's. `suspend(false)`
stops work while retaining local ownership. Use a fresh `update` on
activation. For many tabs, release inactive neighborhoods and keep
only currently displayed panes active. Configure smaller limits per
pane for split views. There is no automatic global memory governor.

## Memory and threading

Each level charges immutable body data independently. The local charge
is `sizeof(RetrievedEvent)` plus the lengths of hostname, process, tag,
message and attachment format. The LRU additionally estimates node and
owner overhead as described in the [protocol](rpc-protocol.md#viewports-and-cache).
Payload sums saturate or use subtraction before addition. Demand tops
out at 65,536 rows and distance at 32 configured screens before bias.
The separate count and byte limits also apply on 32-bit builds.

Up to 32 MiB of local body charges per active tab can coexist with the
32 MiB shared LRU. The per-result admission check happens after native
decoding. In flight, the server limits and outstanding call count bound
temporary ownership. With the standard server an ordinary multi-ID call
allows 1 MiB of native data and the single-event allowance is 12 MiB
plus native object overhead. Budget for up to three concurrent replies,
wire and decoder buffers, request ID vectors and any caller-held snapshots.
Lowering the local response cap cannot shrink an already decoded reply.
Containers, allocator slack, dirty flags, slots, KJ branches and inspection
references are additional. Summed charges overcount shared bodies.
LRU eviction alone does not prove any memory was freed.

The core requires serialized access. The native adapter, registered peers
and their session run on one KJ loop. No lock spans a call, callback or
wait. The accepted [desktop delivery model](viewer-architecture.md#asynchronous-delivery)
places that loop on a shared worker. Only the worker accesses the controller.
The Qt table consumes bounded immutable snapshots and rejects stale
deliveries. Bridge details, clipping and actual frame costs await UI work.

## V0.1 measurement method

These tables preserve the original V0.1 baseline. The [V0.1.1 experiment](viewer-navigation-latency.md) measures movement across independent turns.

Build the optional Release targets `logweaver-prefetch-bench` and
`logweaver-rpc-prefetch-bench`. The first uses only the independent
index and standard library. The second uses the project's RPC fixture
with RPC tests enabled. These are comparative engineering measurements
on GCC 13.3, Linux x64 under WSL2, -O3, Ryzen 7 3700X. The same host
runs all cooperating components. There are no timing gates.

The [core experiment](../tests/benchmarks/prefetch.cpp) uses synthetic
keys and a controllable source. The [RPC experiment](../tests/rpc/prefetch.cpp)
uses an isolated temporary SQLite database of 100,000 synthetic events
for each message profile and explicit 127.0.0.1. Short messages have
48 bytes. Mixed messages use 96 bytes for 90%, 4 KiB for 9% and
16 KiB for 1%. The pressure trace substitutes 384 KiB messages.
All traces have four warm-up moves and 20 measured moves per tab,
without a sleep between moves. Medians and nearest-rank p95 use the
measured moves. Cumulative counters include warm-up and cold loading.

### Local costs

Sliding advances ten rows. The old-history, late and tail traces append
an event outside the window, insert beside the anchor or advance the
newest edge respectively. They share a growing index. Index mutation
itself is outside timing. Rapid replaces eight outstanding plans before
serving the ninth. Planning includes reconciliation and ticket selection.
Acceptance includes validation, admission and eviction, excluding source
construction. Paint is a scan of all visible keys and cells averaged
over 100 passes per move, without text rendering. Placeholders count
unavailable visible positions over the 20 measured moves.

| N at start | Rows | Text | Trace | Plan µs | Accept µs | Paint µs | Peak charged MiB | Cancelled | Placeholders |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 100,000 | 50 | short | slide | 14.35 / 17.49 | 3.98 / 6.68 | 0.38 / 0.39 | 0.15 | 0 | 0 |
| 100,000 | 50 | mixed | slide | 14.79 / 20.93 | 4.91 / 7.37 | 0.38 / 0.55 | 0.41 | 0 | 0 |
| 100,000 | 100 | short | slide | 22.06 / 25.45 | 4.52 / 5.11 | 0.81 / 0.93 | 0.23 | 0 | 0 |
| 100,000 | 100 | mixed | slide | 22.45 / 25.55 | 8.16 / 11.99 | 0.81 / 0.92 | 0.62 | 0 | 0 |
| 100,000 | 200 | short | slide | 39.41 / 49.23 | 8.30 / 9.04 | 1.69 / 3.24 | 0.38 | 0 | 0 |
| 100,000 | 200 | mixed | slide | 40.93 / 47.56 | 12.19 / 20.73 | 1.66 / 2.49 | 1.05 | 0 | 0 |
| 1,000,000 | 50 | short | slide | 14.35 / 18.18 | 2.85 / 3.54 | 0.39 / 0.47 | 0.15 | 0 | 0 |
| 1,000,000 | 50 | mixed | slide | 14.25 / 19.56 | 3.15 / 4.03 | 0.39 / 0.42 | 0.41 | 0 | 0 |
| 1,000,000 | 100 | short | slide | 23.09 / 26.73 | 4.57 / 5.11 | 0.84 / 0.92 | 0.23 | 0 | 0 |
| 1,000,000 | 100 | mixed | slide | 23.39 / 26.53 | 4.91 / 5.50 | 0.85 / 1.03 | 0.62 | 0 | 0 |
| 1,000,000 | 200 | short | slide | 39.95 / 45.89 | 8.16 / 9.63 | 1.67 / 1.92 | 0.38 | 0 | 0 |
| 1,000,000 | 200 | mixed | slide | 40.34 / 44.12 | 8.79 / 9.43 | 1.68 / 1.77 | 1.05 | 0 | 0 |
| 1,000,000 | 100 | mixed | rapid | 593.94 / 643.66 | 5.21 / 6.49 | 0.85 / 1.00 | 0.62 | 384 | 0 |
| 1,000,000 | 100 | mixed | pressure | 24.32 / 26.93 | 11.35 / 14.64 | 0.82 / 1.06 | 31.52 | 0 | 320 |
| 1,000,000 | 100 | mixed | old history | 14.54 / 16.12 | 0.00 / 0.00 | 0.79 / 0.93 | 0.43 | 0 | 0 |
| 1,000,024 | 100 | mixed | tail | 10.96 / 12.68 | 2.16 / 2.46 | 0.78 / 0.95 | 0.27 | 0 | 0 |
| 1,000,048 | 100 | mixed | late | 20.59 / 21.82 | 3.64 / 3.93 | 0.80 / 0.96 | 0.45 | 0 | 0 |
| 10,000,000 | 50 | short | slide | 16.07 / 18.87 | 2.95 / 3.44 | 0.40 / 0.49 | 0.15 | 0 | 0 |
| 10,000,000 | 50 | mixed | slide | 14.54 / 18.87 | 3.10 / 3.64 | 0.39 / 0.53 | 0.41 | 0 | 0 |
| 10,000,000 | 100 | short | slide | 24.03 / 29.19 | 4.57 / 5.11 | 0.83 / 0.85 | 0.23 | 0 | 0 |
| 10,000,000 | 100 | mixed | slide | 23.00 / 28.79 | 4.77 / 5.31 | 0.83 / 0.91 | 0.62 | 0 | 0 |
| 10,000,000 | 200 | short | slide | 41.42 / 62.60 | 8.06 / 8.84 | 1.70 / 2.87 | 0.38 | 0 | 0 |
| 10,000,000 | 200 | mixed | slide | 42.70 / 58.86 | 9.14 / 10.81 | 1.70 / 2.17 | 1.05 | 0 | 0 |

Local peak process RSS was 334.51 MiB across all sizes, including initial vector construction and generator buffers.

### Actual loopback delivery

Each RPC trace uses 100,000 chronological entries. The slide steps are one row, ten rows or a page. Reverse turns after twelve steps. Jump uses distant positions. Incident revisits three overlapping windows. The two-tab case offsets by half a screen, the four-tab case spaces origins 20,000 rows apart. Multi-tab measurements alternate owners on one connection. Rapid submits eight intermediate jump plans before each final visible-only range. The other jump trace intentionally leaves prefetch enabled. Time begins at the update and ends when the first or all visible bodies are observed locally. Drain background work before the next measured move. This favors prefetch over a continuous stream of moves.

The shared policy uses Tab::cached followed by the original Tab::lookup on misses. Local adds a neighborhood without prefetch. Balanced and directed add two extra screens per side or a directional bias. Hit counts are immediately ready visible positions, including the cold start. Avoided counts equal those hits versus fetching every visible row on every update. Positions include extra work, so they can exceed total visible demand. Useful and unused count prefetch deliveries displayed later and still unused at trace end, including evictions. Time pairs are median / p95 in µs.

| Text | Rows | Trace | Policy | First | Complete | Hits / total | Hit % | Calls | Positions | Cancelled | Useful / unused |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| short | 50 | ten | shared | 1.47 / 1.57 | 209.02 / 300.61 | 920 / 1200 | 76.7 | 24 | 280 | 0 | 0 / 0 |
| short | 100 | ten | shared | 2.26 / 3.54 | 217.86 / 323.40 | 2070 / 2400 | 86.2 | 24 | 330 | 0 | 0 / 0 |
| short | 200 | ten | shared | 5.70 / 5.90 | 220.12 / 364.09 | 4370 / 4800 | 91.0 | 24 | 430 | 0 | 0 / 0 |
| short | 50 | ten | local | 10.42 / 35.67 | 211.57 / 309.55 | 920 / 1200 | 76.7 | 24 | 280 | 0 | 0 / 0 |
| short | 100 | ten | local | 11.10 / 17.20 | 212.51 / 283.60 | 2070 / 2400 | 86.2 | 24 | 330 | 0 | 0 / 0 |
| short | 200 | ten | local | 17.10 / 24.17 | 230.59 / 378.53 | 4370 / 4800 | 91.0 | 25 | 430 | 0 | 0 / 0 |
| short | 50 | ten | balanced | 16.75 / 25.25 | 16.80 / 25.25 | 1150 / 1200 | 95.8 | 28 | 480 | 0 | 230 / 200 |
| short | 100 | ten | balanced | 26.93 / 28.30 | 26.93 / 28.30 | 2300 / 2400 | 95.8 | 32 | 730 | 0 | 230 / 400 |
| short | 200 | ten | balanced | 42.84 / 51.98 | 42.84 / 52.08 | 4600 / 4800 | 95.8 | 39 | 1230 | 0 | 230 / 800 |
| short | 50 | ten | directed | 19.60 / 23.98 | 19.60 / 24.08 | 1150 / 1200 | 95.8 | 28 | 530 | 0 | 230 / 250 |
| short | 100 | ten | directed | 29.09 / 39.80 | 29.14 / 39.80 | 2300 / 2400 | 95.8 | 33 | 830 | 0 | 230 / 500 |
| short | 200 | ten | directed | 49.48 / 80.48 | 49.53 / 80.48 | 4600 / 4800 | 95.8 | 42 | 1430 | 0 | 230 / 1000 |
| mixed | 50 | ten | shared | 1.38 / 1.47 | 207.99 / 283.21 | 920 / 1200 | 76.7 | 24 | 280 | 0 | 0 / 0 |
| mixed | 100 | ten | shared | 2.31 / 3.44 | 217.37 / 275.55 | 2070 / 2400 | 86.2 | 24 | 330 | 0 | 0 / 0 |
| mixed | 200 | ten | shared | 5.99 / 6.39 | 218.99 / 318.39 | 4370 / 4800 | 91.0 | 24 | 430 | 0 | 0 / 0 |
| mixed | 100 | one | shared | 2.36 / 2.46 | 167.35 / 204.99 | 2277 / 2400 | 94.9 | 24 | 123 | 0 | 0 / 0 |
| mixed | 100 | page | shared | 721.29 / 813.17 | 721.29 / 813.17 | 0 / 2400 | 0.0 | 24 | 2400 | 0 | 0 / 0 |
| mixed | 100 | reverse | shared | 2.31 / 4.03 | 3.69 / 312.50 | 2060 / 2400 | 85.8 | 13 | 340 | 0 | 0 / 0 |
| mixed | 100 | jump | shared | 756.23 / 844.52 | 756.23 / 844.52 | 0 / 2400 | 0.0 | 24 | 2400 | 0 | 0 / 0 |
| mixed | 100 | incident | shared | 1.87 / 1.97 | 1.87 / 2.06 | 2200 / 2400 | 91.7 | 3 | 200 | 0 | 0 / 0 |
| mixed | 100 | two tabs | shared | 2.36 / 2.85 | 103.62 / 234.37 | 4420 / 4800 | 92.1 | 25 | 380 | 0 | 0 / 0 |
| mixed | 100 | four tabs | shared | 684.84 / 791.75 | 684.84 / 791.75 | 0 / 9600 | 0.0 | 96 | 9600 | 0 | 0 / 0 |
| mixed | 50 | ten | local | 9.19 / 15.62 | 217.91 / 378.73 | 920 / 1200 | 76.7 | 24 | 280 | 0 | 0 / 0 |
| mixed | 100 | ten | local | 11.10 / 15.53 | 223.66 / 244.00 | 2070 / 2400 | 86.2 | 24 | 330 | 0 | 0 / 0 |
| mixed | 200 | ten | local | 16.07 / 21.13 | 229.80 / 340.60 | 4370 / 4800 | 91.0 | 25 | 430 | 0 | 0 / 0 |
| mixed | 100 | one | local | 6.19 / 7.47 | 162.34 / 193.79 | 2277 / 2400 | 94.9 | 24 | 123 | 0 | 0 / 0 |
| mixed | 100 | page | local | 791.06 / 934.93 | 791.11 / 934.93 | 0 / 2400 | 0.0 | 24 | 2400 | 0 | 0 / 0 |
| mixed | 100 | reverse | local | 12.78 / 17.39 | 14.00 / 338.54 | 2060 / 2400 | 85.8 | 13 | 340 | 0 | 0 / 0 |
| mixed | 100 | jump | local | 764.73 / 1028.29 | 764.83 / 1028.38 | 0 / 2400 | 0.0 | 24 | 2400 | 0 | 0 / 0 |
| mixed | 100 | incident | local | 7.42 / 9.04 | 7.47 / 9.04 | 2200 / 2400 | 91.7 | 3 | 200 | 0 | 0 / 0 |
| mixed | 100 | two tabs | local | 11.10 / 14.84 | 118.61 / 304.83 | 4420 / 4800 | 92.1 | 25 | 380 | 0 | 0 / 0 |
| mixed | 100 | four tabs | local | 815.63 / 1039.98 | 815.68 / 1040.08 | 0 / 9600 | 0.0 | 96 | 9600 | 0 | 0 / 0 |
| mixed | 50 | ten | balanced | 16.51 / 21.91 | 16.51 / 22.01 | 1150 / 1200 | 95.8 | 28 | 480 | 0 | 230 / 200 |
| mixed | 100 | ten | balanced | 26.24 / 29.28 | 26.24 / 29.28 | 2300 / 2400 | 95.8 | 32 | 730 | 0 | 230 / 400 |
| mixed | 200 | ten | balanced | 44.86 / 49.23 | 44.86 / 49.23 | 4600 / 4800 | 95.8 | 39 | 1230 | 0 | 230 / 800 |
| mixed | 100 | rapid | balanced | 1401.51 / 1875.17 | 1401.56 / 1875.17 | 0 / 2400 | 0.0 | 24 | 2400 | 192 | 0 / 0 |
| mixed | 100 | one | balanced | 20.88 / 24.66 | 20.93 / 24.66 | 2300 / 2400 | 95.8 | 32 | 523 | 0 | 23 / 400 |
| mixed | 100 | page | balanced | 87.85 / 108.00 | 87.95 / 108.00 | 2300 / 2400 | 95.8 | 55 | 2800 | 0 | 2300 / 400 |
| mixed | 100 | reverse | balanced | 26.14 / 39.01 | 26.19 / 39.01 | 2300 / 2400 | 95.8 | 21 | 740 | 0 | 240 / 400 |
| mixed | 100 | jump | balanced | 1363.48 / 1434.53 | 1363.53 / 1434.63 | 0 / 2400 | 0.0 | 216 | 12000 | 0 | 0 / 9600 |
| mixed | 100 | incident | balanced | 19.41 / 25.94 | 19.41 / 25.94 | 2300 / 2400 | 95.8 | 11 | 600 | 0 | 100 / 400 |
| mixed | 100 | two tabs | balanced | 25.06 / 46.19 | 25.06 / 46.19 | 4700 / 4800 | 97.9 | 33 | 780 | 0 | 280 / 400 |
| mixed | 100 | four tabs | balanced | 117.28 / 154.09 | 117.33 / 154.09 | 9200 / 9600 | 95.8 | 220 | 11200 | 0 | 9200 / 1600 |
| mixed | 50 | ten | directed | 19.26 / 21.82 | 19.26 / 21.82 | 1150 / 1200 | 95.8 | 28 | 530 | 0 | 230 / 250 |
| mixed | 100 | ten | directed | 29.38 / 40.59 | 29.43 / 40.68 | 2300 / 2400 | 95.8 | 33 | 830 | 0 | 230 / 500 |
| mixed | 200 | ten | directed | 53.31 / 56.60 | 53.36 / 56.70 | 4600 / 4800 | 95.8 | 42 | 1430 | 0 | 230 / 1000 |
| mixed | 100 | one | directed | 23.39 / 32.23 | 23.39 / 32.33 | 2300 / 2400 | 95.8 | 33 | 623 | 0 | 23 / 500 |
| mixed | 100 | page | directed | 104.90 / 136.00 | 104.90 / 136.00 | 2300 / 2400 | 95.8 | 57 | 2900 | 0 | 2300 / 500 |
| mixed | 100 | reverse | directed | 31.50 / 41.86 | 31.54 / 41.86 | 2300 / 2400 | 95.8 | 26 | 920 | 0 | 240 / 580 |
| mixed | 100 | jump | directed | 1330.51 / 1419.79 | 1330.61 / 1419.89 | 0 / 2400 | 0.0 | 216 | 12000 | 0 | 0 / 9600 |
| mixed | 100 | incident | directed | 27.37 / 29.09 | 27.42 / 29.19 | 2300 / 2400 | 95.8 | 15 | 800 | 0 | 100 / 600 |
| mixed | 100 | two tabs | directed | 30.27 / 43.93 | 30.36 / 43.93 | 4700 / 4800 | 97.9 | 34 | 880 | 0 | 250 / 530 |
| mixed | 100 | four tabs | directed | 131.34 / 189.17 | 131.34 / 189.17 | 9200 / 9600 | 95.8 | 228 | 11600 | 0 | 9200 / 2000 |

Charges at trace end in MiB. Unique body bytes count each distinct live native object once by address across the LRU and all controllers after timing. Unrelated bookkeeping, index entries and decoder temporaries are excluded.

| Trace | Policy | Shared | Local sum | Active overflow | Unique bodies |
| --- | --- | --- | --- | --- | --- |
| ten | shared | 0.310 | 0.000 | 0.000 | 0.283 |
| page | shared | 2.282 | 0.000 | 0.000 | 2.080 |
| jump | shared | 2.282 | 0.000 | 0.000 | 2.080 |
| two tabs | shared | 0.352 | 0.000 | 0.000 | 0.320 |
| four tabs | shared | 3.896 | 0.000 | 0.000 | 3.552 |
| ten | local | 0.310 | 0.283 | 0.000 | 0.283 |
| page | local | 2.282 | 1.782 | 0.000 | 2.080 |
| jump | local | 2.282 | 1.770 | 0.000 | 2.080 |
| two tabs | local | 0.352 | 0.565 | 0.000 | 0.320 |
| four tabs | local | 3.896 | 7.128 | 0.000 | 7.128 |
| ten | balanced | 0.690 | 0.629 | 0.000 | 0.629 |
| page | balanced | 2.662 | 1.782 | 0.000 | 2.427 |
| jump | balanced | 3.896 | 1.782 | 0.000 | 3.552 |
| two tabs | balanced | 0.732 | 1.258 | 0.000 | 0.667 |
| four tabs | balanced | 3.896 | 7.128 | 0.000 | 7.128 |
| ten | directed | 0.786 | 0.716 | 0.000 | 0.716 |
| page | directed | 2.757 | 1.782 | 0.000 | 2.514 |
| jump | directed | 3.896 | 1.782 | 0.000 | 3.552 |
| two tabs | directed | 0.827 | 1.432 | 0.000 | 0.753 |
| four tabs | directed | 3.896 | 7.128 | 0.000 | 7.128 |

Loopback benchmark process peak RSS was 25.52 MiB, including client, server and SQLite in the same process.

### Recommendations

Use balanced prefetch for ordinary reading. In the mixed 100-row trace
moving by ten, 2,300 of 2,400 positions were immediately available
(95.8%), up from 2,070 (86.3%) with the LRU alone. Median time to a
complete viewport fell from 217 to 26 µs. This cost 730 requested
positions versus 330. Directional lookahead used 830 for the same hit
count. Select it only when sustained movement justifies extra lead.
Two screens per side cover a page and a further screen. More aggressive
distances remain untested.

The 2,048-entry cap accommodates at least five screens even at 200 rows
and retains recent neighbors for reversals. Keep the 16 MiB byte guard
because text size dominates under pressure. With 100 messages of 384 KiB
the bounded active allowance still leaves 16 placeholders per measured
view. The allowances are starting budgets, subject to real UI memory
and workload measurements.

Repeated distant jumps with full prefetch produced 9,600 unused positions
and 216 calls versus 24 calls with the LRU alone. The V0.1 rapid
trace dropped 192 unsent batches and sent only 24 final batches within
single loop turns. V0.1.1 uses explicit preview during a drag across
multiple turns and activates the latest range on release. See the
[additional latency experiment](viewer-navigation-latency.md).

The local level alone can cost more CPU than the LRU alone on a hot
trace. It provides independent visible ownership and a rendering path
that cannot initiate work. The overlap trace charged about 1.26 MiB
across both local caches but retained only 0.67 MiB of distinct bodies
across all levels. These are fixture results. They exclude actual GUI
work, external transport latency and user-held inspection lifetime.
