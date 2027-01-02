# V0.1.1 navigation under delayed responses

The [viewport controller](viewer-prefetch.md#preview-and-settling) must make
a new position readable even when the previous response is outstanding.
These measurements separate the cost of waiting for a gesture to finish
from actual body delivery. The [earlier V0.1 experiment](viewer-prefetch.md#v01-measurement-method)
drained prefetch between movements and is a different workload.

## Reproduction and scope

Build the optional Release target `logweaver-rpc-navigation-bench` with
RPC tests enabled. The [source](../tests/rpc/navigation.cpp) uses GCC
13.3 on x86-64 Linux under WSL2 on a Ryzen 7 3700X in this run. A
cooperating LogWeaver server and native client communicate over explicit
IPv4 loopback at 127.0.0.1. The fixture seeds 20,000 synthetic SQLite
events with 48-byte messages in a temporary directory. Each trial starts
with an empty tab and empty shared LRU. The connection stays open.

The [test service](../src/rpc/service.cpp) adds **response latency**
after encoding each complete event response and before delivery.
The configured delay is extra time on top of the real RPC round trip.
The callback and position counter exist only under
`LOGWEAVER_RPC_TESTING`. Each reply awaits its own KJ timer.
The loop, database reads and unrelated calls keep progressing. No
external network, system settings or production delays are involved.

After a discarded warm-up, run three trials per configuration. Seven
positions per trial are scheduled against absolute monotonic KJ
deadlines, independent of earlier network completions. Only after the
last movement does the benchmark drain the current plan. Scheduler
jitter can affect individual deadlines. These are real loopback calls
with a simulated extra wait. Purely local planner tests use a controlled
clock and synthetic completions and do not supply these timings.

- **One**, **Ten** and **Page** advance by one row, ten rows or the
  visible height. **Newer** and **Older** move 40 rows per step.
- **Reverse** goes forward 40 rows per step and then back 350 rows.
  The last-move timings measure recovery after this reversal.
- **Jumps** moves among distant regions. **Drag** crosses 900 rows
  per move with an additional 180 ms mid-gesture pause.
- **Rapid** advances 180 rows at a time. **Tail** extends the index
  by ten previously unmaterialized events each step and follows its
  newest edge. All policies load immediately in Tail.
- **Visible** requests visible misses only. **Symmetric** and
  **Directional** use two screens on either side or up to three ahead
  and one behind. **Preview** treats movement as rapid with the
  default 100 ms settling delay, except that Drag activates immediately
  on release. Normal symmetric prefetch follows activation. At 100 ms
  cadence the next movement is processed before any coincident deadline.
  This is a comparison policy. Real slow input should load immediately.

## Reading the table

Timings are milliseconds. Each value is the median of three trials
apart from peak work, which is the maximum observed. There are too
few repeats for tail-percentile claims.

- **Step** is the scheduled movement interval and **Delay** the added
  response time. **Ready** counts immediately available visible bodies
  across all seven updates, including the cold start. Uncached preview
  still displays timestamps.
- **Wait** is the measured intentional settling stage from the final
  movement until activation. **First** measures time from the final
  movement to the first previously missing final body. **Full** measures
  time to complete final readiness. **Active** is time from activation
  to complete readiness. Already complete final ranges have zero
  remaining delivery time. Prefetch completion is outside these timings.
- **Calls** and **IDs** count actual server requests and requested
  positions over the whole trial, including background work. **Unused**
  counts prefetched bodies never displayed by trial end. **Cancel**
  counts cancelled controller tickets. **Stale** counts obsolete
  completions reaching the local cache. Dropped KJ branches can suppress
  a callback even after the server accepted its request.
- **KiB** measures retained local body charges after draining, including
  any additional visible allowance. Shared LRU charges, allocator overhead
  and index storage are separate. **Peak** samples local outstanding
  tickets and positions at viewport updates and during the final drain.
  Shorter peaks between samples can be missed.

| Trace | Rows | Step | Delay | Policy | Ready % | Wait | First | Full | Active | Calls | IDs | Unused | Cancel | Stale | KiB | Peak jobs / IDs |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| One | 50 | 100 | 20 | Visible | 84.0 | 0.0 | 20.58 | 20.58 | 20.58 | 7 | 56 | 0 | 0 | 0 | 18.5 | 1 / 50 |
| One | 50 | 100 | 20 | Symmetric | 85.7 | 0.0 | 0.00 | 0.00 | 0.00 | 11 | 256 | 200 | 0 | 0 | 84.5 | 2 / 114 |
| One | 50 | 100 | 20 | Directional | 85.7 | 0.0 | 0.00 | 0.00 | 0.00 | 11 | 306 | 250 | 0 | 0 | 101.0 | 2 / 114 |
| One | 50 | 100 | 20 | Preview | 0.0 | 100.2 | 121.28 | 121.28 | 21.14 | 5 | 250 | 200 | 0 | 0 | 82.5 | 2 / 114 |
| Ten | 100 | 33 | 20 | Visible | 77.1 | 0.0 | 20.57 | 20.57 | 20.57 | 7 | 160 | 0 | 0 | 0 | 52.8 | 1 / 100 |
| Ten | 100 | 33 | 20 | Symmetric | 85.7 | 0.0 | 0.00 | 0.00 | 0.00 | 11 | 510 | 350 | 0 | 0 | 168.3 | 2 / 164 |
| Ten | 100 | 33 | 20 | Directional | 85.7 | 0.0 | 0.00 | 0.00 | 0.00 | 12 | 550 | 386 | 0 | 0 | 180.2 | 2 / 164 |
| Ten | 100 | 33 | 20 | Preview | 0.0 | 100.2 | 121.78 | 121.78 | 21.57 | 9 | 500 | 400 | 0 | 0 | 165.0 | 2 / 164 |
| Page | 200 | 100 | 50 | Visible | 0.0 | 0.0 | 51.58 | 51.64 | 51.64 | 14 | 1400 | 0 | 0 | 0 | 462.1 | 2 / 200 |
| Page | 200 | 100 | 50 | Symmetric | 25.1 | 0.0 | 2.41 | 51.88 | 51.88 | 29 | 1864 | 464 | 0 | 0 | 615.3 | 3 / 264 |
| Page | 200 | 100 | 50 | Directional | 25.1 | 0.0 | 2.43 | 51.85 | 51.85 | 32 | 2064 | 632 | 0 | 0 | 670.7 | 3 / 264 |
| Page | 200 | 100 | 50 | Preview | 0.0 | 100.2 | 151.91 | 152.04 | 51.82 | 16 | 1000 | 800 | 0 | 0 | 330.1 | 3 / 264 |
| Newer | 100 | 16 | 0 | Visible | 51.4 | 0.0 | 0.48 | 0.48 | 0.48 | 7 | 340 | 0 | 0 | 0 | 112.2 | 1 / 100 |
| Newer | 100 | 16 | 0 | Symmetric | 85.7 | 0.0 | 0.00 | 0.00 | 0.00 | 15 | 740 | 400 | 0 | 0 | 244.3 | 2 / 164 |
| Newer | 100 | 16 | 0 | Directional | 85.7 | 0.0 | 0.00 | 0.00 | 0.00 | 17 | 840 | 500 | 0 | 0 | 277.3 | 2 / 164 |
| Newer | 100 | 16 | 0 | Preview | 0.0 | 100.2 | 101.47 | 101.47 | 1.32 | 9 | 500 | 400 | 0 | 0 | 165.0 | 2 / 164 |
| Newer | 100 | 16 | 20 | Visible | 14.3 | 0.0 | 4.67 | 20.82 | 20.82 | 7 | 340 | 0 | 0 | 0 | 99.0 | 2 / 140 |
| Newer | 100 | 16 | 20 | Symmetric | 62.3 | 0.0 | 0.00 | 0.00 | 0.00 | 11 | 572 | 272 | 0 | 0 | 188.8 | 3 / 172 |
| Newer | 100 | 16 | 20 | Directional | 62.3 | 0.0 | 0.00 | 0.00 | 0.00 | 13 | 672 | 372 | 0 | 0 | 221.8 | 3 / 172 |
| Newer | 100 | 16 | 20 | Preview | 0.0 | 100.2 | 121.76 | 121.76 | 21.59 | 9 | 500 | 400 | 0 | 0 | 165.0 | 2 / 164 |
| Newer | 100 | 16 | 50 | Visible | 0.0 | 0.0 | 18.78 | 51.17 | 51.17 | 7 | 340 | 0 | 4 | 0 | 33.0 | 3 / 180 |
| Newer | 100 | 16 | 50 | Symmetric | 0.0 | 0.0 | 6.63 | 51.68 | 51.68 | 13 | 712 | 420 | 2 | 0 | 175.6 | 3 / 208 |
| Newer | 100 | 16 | 50 | Directional | 0.0 | 0.0 | 6.63 | 51.46 | 51.46 | 14 | 774 | 428 | 2 | 0 | 178.2 | 3 / 208 |
| Newer | 100 | 16 | 50 | Preview | 0.0 | 100.2 | 151.67 | 151.67 | 51.53 | 9 | 500 | 400 | 0 | 0 | 165.0 | 2 / 164 |
| Newer | 100 | 16 | 100 | Visible | 0.0 | 0.0 | 69.70 | 101.18 | 101.18 | 7 | 340 | 0 | 4 | 0 | 33.0 | 3 / 180 |
| Newer | 100 | 16 | 100 | Symmetric | 0.0 | 0.0 | 69.73 | 100.67 | 100.67 | 14 | 752 | 400 | 4 | 0 | 165.0 | 3 / 172 |
| Newer | 100 | 16 | 100 | Directional | 0.0 | 0.0 | 68.80 | 100.84 | 100.84 | 14 | 752 | 400 | 4 | 0 | 165.0 | 3 / 172 |
| Newer | 100 | 16 | 100 | Preview | 0.0 | 100.2 | 201.74 | 201.74 | 101.58 | 9 | 500 | 400 | 0 | 0 | 165.0 | 2 / 164 |
| Older | 100 | 33 | 100 | Visible | 0.0 | 0.0 | 34.77 | 101.27 | 101.27 | 7 | 340 | 0 | 4 | 0 | 33.0 | 3 / 180 |
| Older | 100 | 33 | 100 | Symmetric | 0.0 | 0.0 | 4.73 | 101.70 | 101.70 | 13 | 712 | 420 | 2 | 0 | 175.6 | 3 / 208 |
| Older | 100 | 33 | 100 | Directional | 0.0 | 0.0 | 4.66 | 101.58 | 101.58 | 14 | 774 | 428 | 2 | 0 | 178.2 | 3 / 208 |
| Older | 100 | 33 | 100 | Preview | 0.0 | 100.2 | 201.65 | 201.65 | 101.47 | 9 | 500 | 400 | 0 | 0 | 165.0 | 2 / 164 |
| Reverse | 100 | 33 | 50 | Visible | 11.4 | 0.0 | 51.05 | 51.05 | 51.05 | 7 | 400 | 0 | 1 | 0 | 105.6 | 2 / 140 |
| Reverse | 100 | 33 | 50 | Symmetric | 38.9 | 0.0 | 51.48 | 51.48 | 51.48 | 12 | 710 | 310 | 1 | 0 | 221.2 | 3 / 180 |
| Reverse | 100 | 33 | 50 | Directional | 38.9 | 0.0 | 51.48 | 51.48 | 51.48 | 14 | 810 | 410 | 1 | 0 | 254.2 | 3 / 180 |
| Reverse | 100 | 33 | 50 | Preview | 0.0 | 100.2 | 151.81 | 151.81 | 51.60 | 9 | 500 | 400 | 0 | 0 | 165.0 | 2 / 164 |
| Jumps | 50 | 50 | 50 | Visible | 0.0 | 0.0 | 50.82 | 50.82 | 50.82 | 7 | 350 | 0 | 6 | 0 | 16.5 | 1 / 50 |
| Jumps | 50 | 50 | 50 | Symmetric | 0.0 | 0.0 | 51.26 | 51.26 | 51.26 | 17 | 934 | 200 | 12 | 0 | 82.5 | 2 / 114 |
| Jumps | 50 | 50 | 50 | Directional | 0.0 | 0.0 | 51.30 | 51.30 | 51.30 | 17 | 934 | 200 | 12 | 0 | 82.5 | 2 / 114 |
| Jumps | 50 | 50 | 50 | Preview | 0.0 | 100.2 | 151.47 | 151.47 | 51.30 | 5 | 250 | 200 | 0 | 0 | 82.5 | 2 / 114 |
| Drag | 100 | 33 | 100 | Visible | 0.0 | 0.0 | 101.28 | 101.28 | 101.28 | 7 | 700 | 0 | 5 | 0 | 66.0 | 1 / 100 |
| Drag | 100 | 33 | 100 | Symmetric | 0.0 | 0.0 | 101.60 | 101.60 | 101.60 | 23 | 1612 | 528 | 11 | 0 | 240.3 | 2 / 164 |
| Drag | 100 | 33 | 100 | Directional | 0.0 | 0.0 | 101.47 | 101.47 | 101.47 | 23 | 1612 | 528 | 11 | 0 | 240.3 | 2 / 164 |
| Drag | 100 | 33 | 100 | Preview | 0.0 | 0.0 | 101.70 | 101.70 | 101.66 | 9 | 500 | 400 | 0 | 0 | 165.0 | 2 / 164 |
| Rapid | 200 | 16 | 50 | Visible | 0.0 | 0.0 | 35.37 | 51.75 | 51.75 | 14 | 1280 | 0 | 11 | 0 | 66.0 | 3 / 252 |
| Rapid | 200 | 16 | 50 | Symmetric | 0.0 | 0.0 | 51.31 | 51.37 | 51.37 | 24 | 1920 | 800 | 9 | 0 | 330.1 | 3 / 328 |
| Rapid | 200 | 16 | 50 | Directional | 0.0 | 0.0 | 51.93 | 51.98 | 51.98 | 24 | 1920 | 800 | 9 | 0 | 330.1 | 3 / 328 |
| Rapid | 200 | 16 | 50 | Preview | 0.0 | 100.2 | 152.00 | 152.14 | 51.95 | 16 | 1000 | 800 | 0 | 0 | 330.1 | 3 / 264 |
| Tail | 50 | 50 | 20 | Visible | 68.6 | 0.0 | 20.73 | 20.73 | 20.73 | 7 | 110 | 0 | 0 | 0 | 36.3 | 1 / 50 |
| Tail | 50 | 50 | 20 | Symmetric | 68.6 | 0.0 | 20.66 | 20.66 | 20.66 | 9 | 210 | 100 | 0 | 0 | 69.3 | 2 / 100 |
| Tail | 50 | 50 | 20 | Directional | 68.6 | 0.0 | 20.62 | 20.62 | 20.62 | 9 | 210 | 100 | 0 | 0 | 69.3 | 2 / 100 |
| Tail | 50 | 50 | 20 | Preview | 68.6 | 0.0 | 20.65 | 20.65 | 20.65 | 9 | 210 | 100 | 0 | 0 | 69.3 | 2 / 100 |

## Interpretation and guidance

For continuous forward travel at 16 ms per 40 rows, symmetric and
directional prefetch respectively delivered 85.7% and
85.7% immediate hits at zero added latency. With 20 ms
extra the corresponding figures were 62.3% and
62.3%, for 572 and 672
requested positions. At 100 ms extra, symmetric readiness fell to
0.0%. At reversal, readiness of the final window took
51.48 ms with symmetric and 51.48 ms with
directional prefetch. The default remains symmetric. Use directional
bias selectively when the actual gesture and workload justify it.

On the rapid 200-row trace with 50 ms additional latency, symmetric
prefetch sent 24 calls for 1920 positions.
Waiting for the final range reduced that to 16 calls
and 1000 positions including the restored neighborhood.
Full readiness cost 152.14 ms from the last movement, including
100.19 ms of waiting. The hold gesture used no settling
delay on release. With a 100 ms response delay it needed
101.70 ms to display the final bodies. Server counters
were checked before every preview activation and remained at their
pre-gesture values.

Use immediate ordinary demand on a responsive local connection. Rapid
preview deliberately favors fewer intermediate transfers over early
body readiness. At higher latency favor preview for sustained fast
movement and dragging, then measure whether a smaller neighborhood
is warranted. Visible-only jumps can cost fewer total positions than
preview followed by full prefetch. A cold seven-move run is short,
so unused prefetch includes neighbors that might help on a later
gesture. No stale ticket reached the cache in these trials. This
does not establish that cancelled server work was free. These delays
model neither bandwidth constraints nor a real remote deployment.
