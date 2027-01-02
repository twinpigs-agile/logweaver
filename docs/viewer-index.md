# Chronological presentation index (V0)

[ADR 0028](adr/0028-chronological-presentation-index.md) implements the
ordering chosen in [ADR 0027](adr/0027-event-index-timestamps.md).
The [C++20 interface](../src/viewer/chronologicalindex.hpp) and
[implementation](../src/viewer/chronologicalindex.cpp) need only standard
C++ and the project's type declarations. V0 adds a headless component and
a tested integration example. The normal RPC path still owns its original
arrays. No graphical viewer runs yet.

## One ordering and two physical directions

One owner serializes use of one `ChronologicalIndex` per logical selection
and established database history. `ChronologicalLess` compares the two signed
64-bit fields of [EventIndexEntry](../src/query/executor.hpp), first
`time.ns` and then `ingestion_id`. It uses direct comparisons across the
full timestamp domain. Display offsets play no role. A timestamp may
repeat without limit.

The first nonempty accepted batch, sorted and deduplicated, supplies the
key at zero-based position `size / 2` (upper median for even sizes).
Given keys 1 through 6 in chronological rank order, pivot 4 produces the
following layout.

| Sequence | Keys |
| --- | --- |
| Physical past, strictly below pivot | 3, 2, 1 |
| Physical future, at or above pivot | 4, 5, 6 |
| Logical rows, reverse past followed by future | 1, 2, 3, 4, 5, 6 |

Movement of the viewport, selection changes within the query and later
pages leave that key fixed. Erasing 4 or even erasing every row also
leaves it fixed. `clear` starts another selection with spare capacity
intact. `reset(database)` starts over and frees both allocations.

For a row r below the past count p, use physical index p − 1 − r.
Otherwise use r − p in future. `operator[]` takes a valid row and `at`
checks it. Both return values in O(1). `copy(first, destination)` checks
the whole range before writing and costs O(window size) even across the
pivot. Mutations can invalidate physical addresses and logical positions.
No iterator or element reference escapes.

`lower_bound` searches one side, using reverse iterators over past.
The other side is entirely before or after the search range. Uniqueness
lets `upper_bound` advance one row on equality. Both return `size()` at
end. `find` and strict `predecessor` and `successor` return optional
logical rows. All take O(log N) with the complete key. There is no
ID-only lookup table or linear viewport scan.

## Mutations

Pass a disposable vector by move to `insert` or `erase`. An lvalue makes
a copy. `insert_copy` accepts borrowed contiguous entries. The owner
guarantees positive IDs with one immutable timestamp each. Batch operations
reject nonpositive IDs. A changed time under the same ID is a contract
violation checked in the test oracle. Detecting arbitrary identity
violations in production would require a second index or a full scan.

1. Recognize ascending input or reverse descending input. Otherwise sort
   once. Collapse adjacent equal keys. Entirely disjoint outward batches
   skip stored-key checks. For overlap, check only candidates within the
   current extents by binary search and remove replays in the input.
2. Split the remaining batch at the pivot by lower bound. Reverse
   iterators represent the past input. Compute the exact increase and
   reserve both destinations before either membership changes.
3. Append directly into empty sides or beyond a physical end. Otherwise
   grow within prepared capacity and merge backwards with the side's
   comparator. For i old and j incoming unread entries, the write boundary
   is k = i + j. While j is positive the next slot k − 1 is at or beyond
   i. Read the later physical element before writing that slot. The
   separate input stays valid. Once j reaches zero the untouched prefix
   is already correct. Publish the first pivot only after success.

For batch B, interior candidates C and shifted old entries S, the cost
without relocation is O(B log B + C log N + S) for unsorted input.
Ordered outward growth is amortized O(B). A single insertion next to the
pivot can shift nearly a whole side. Both sides may move on an update.
The fixed pivot can become very unbalanced.

`erase_one` searches then shifts a suffix. Batch erasure sorts and splits
the removal keys, starts at a lower bound per side and compacts survivors
in one forward pass. The remaining tail moves once into the gap. Absent
and repeated keys are harmless. Worst case O(B log B + N). Removals
retain capacity. Remove known missing events explicitly after retention
when appropriate. ID gaps and body-cache eviction carry no deletion
information.

### Capacity and failure

Check totals and increases by subtraction before addition. Each contiguous
side is limited to the smaller of `vector::max_size()` and
`PTRDIFF_MAX / sizeof(EventIndexEntry)`. This gives at most 134,217,727
entries per side with conventional signed 32-bit pointer differences.
Both sides together fit the unsigned byte count on supported platforms.
Available contiguous address space, other owners and overlapping old and
new allocations can reduce practical limits considerably, especially on
x86. Capacity grows by roughly half, or directly to a larger request.
No custom allocator or per-event allocation is needed.

Validation, sorting and both reservations precede logical mutation.
A failed second reservation can leave extra spare space on the first
side. Entries and pivot survive unchanged. Entry default construction
and trivial copies into reserved space cannot throw. A moved input can
be consumed on failure. The caller can retry from a retained committed
page. A new selection token is allocated before invalidating old state.

## From a tab to a viewport

The [integration test](../tests/rpc/viewer.cpp) establishes a database,
interrupts one page, commits arrivals, then retries and finishes history.
Track a delivered count separately for each range. On the owning thread
copy the span from that count to `Tab::committed(range)`. Advance the
count only when insertion succeeds. Never sort `Tab::entries` in place.
A provisional suffix belongs to Tab alone. It can resume a retained
prefix or roll back unconfirmed data on interruption or failure. Neither
case exposes provisional rows or requires a presentation rollback.

Only the [retrieval model](../src/rpc/viewer.hpp) knows whether history is
complete, and owns H, L, U, page positions, direction and retries. Both
streams can land anywhere on either side of the pivot. Time extrema,
apparently continuous rows, pivot and partition sizes say nothing about
unmaterialized matches. No presentation coordinate enters a continuation.
The 500 ms automatic refresh policy and immediate manual refresh stay
independent of this component.

The future viewer should capture a visible selected row, otherwise the
center row, leaving any off-screen selection alone. `capture` keeps
the key, signed vertical pixel offset and a shared selection token
containing the UUID. `resolve` uses lower bound for the exact ID and
time or the first surviving successor, falling back to the preceding
row at the end. The offset survives. Empty or unrelated selections
return no placement. Follow Tail requests bottom alignment of the
latest chronological row regardless of the old offset.

The owner must discard or reset the index and delivery counts on a
new query or lost continuity, including a rewind or known restore with
the same UUID under [ADR 0022](adr/0022-persistent-database-identity.md).
Each new selection has a distinct token even across tabs sharing a UUID.
An anchor holds no vector storage. See [navigation](viewer-navigation.md#restoring-the-viewport)
for clipping and selection behavior.

After resolving an anchor, pass the new logical range to the
[V0.1 controller](viewer-prefetch.md). It reuses immutable bodies
by complete key and requests missing positions in bounded batches.
Each index selection exposes its token for invalidation. The per-tab
cache owns only bounded references independently of the shared LRU. A future
handoff might retain just continuations, watermarks, boundaries and
provisional entries in the retrieval layer, moving a committed vector
to presentation once. This requires revisiting Tab's positional access,
retry after failed insertion and navigation over incomplete ranges.
V0 retains both owners. The [desktop architecture](viewer-architecture.md)
assigns both to the KJ worker and hands bounded snapshots to the Qt
table. Bridge details and search across incomplete history remain open.

## Reproducing the experiment

On a Linux system with CMake, Ninja, GCC and a configured GoogleTest package
the [tests](../tests/viewer/chronologicalindex.cpp) and optional
[benchmark](../tests/benchmarks/viewer.cpp) build independently.

```sh
cmake -S . -B build/v0-index -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DLOGWEAVER_BUILD_DAEMON=OFF -DLOGWEAVER_BUILD_SQLITE_QUERY=OFF \
  -DLOGWEAVER_BUILD_EXAMPLES=OFF -DBUILD_TESTING=ON
cmake --build build/v0-index --target logweaver_viewer_tests logweaver-viewer-bench
build/v0-index/logweaver_viewer_tests
build/v0-index/logweaver-viewer-bench
```

Measurements below use one thread, GCC 13.3 with -O3 -DNDEBUG, x86-64
Linux under WSL2 on a Ryzen 7 3700X with 15 GiB available to Linux.
Input generation, restoration, SQLite, RPC and rendering are outside
the measured operations. Use these figures for scale, without regression
thresholds. Each triple gives **median / p95 / maximum**. After a warm-up
there are 20 trials per fixed input (nearest-rank p95). The sustained
series instead records all 100 starts including the first growth.

Seed 20270102 generates synthetic entries. Initially N distinct times
are evenly spaced at 2B events per second. Each current batch represents
500 ms of ingestion. Delay runs subtract independent uniform jitter
from zero up to the stated limit. One very late event shares the pivot
time with a greater ID to force almost half the index to move. At B =
5,000 and N = 10 million this is roughly 500 seconds late. Uniform
insertions use random existing timestamps and fresh IDs.

Steady-state insertions start with sufficient capacity and restore the
base between trials. The single ascending vector baseline specializes
in the same disjoint sorted inputs, validating IDs and order, collapsing
duplicates and inserting a range at an end. Both avoid sorting and
allocation for these outward extensions. Both take ownership of the input
and include releasing it in the timed operation. In the paired case each older extension is
followed by a newer one. Backfill shifts all N old entries in the single
vector and zero in the two-vector index. Both shift zero on forward
append. Counts describe logical movement, excluding initialization,
new entries and implementation-specific memory traffic.

### Results at B = 5,000

| Operation (µs) | 100,000 | 1 million | 10 million |
| --- | --- | --- | --- |
| Initial sorted N | 658.4 / 694.3 / 737.9 | 9,162.5 / 9,607.2 / 10,686.3 | 99,309.5 / 110,578.0 / 111,405.0 |
| Older | 7.5 / 12.9 / 17.5 | 7.6 / 7.6 / 9.5 | 7.5 / 7.8 / 8.5 |
| Older, single | 34.3 / 41.7 / 48.1 | 503.6 / 840.3 / 916.8 | 10,874.1 / 11,124.1 / 11,276.2 |
| Newer | 7.5 / 8.8 / 12.0 | 7.4 / 7.6 / 7.6 | 7.4 / 7.4 / 7.4 |
| Newer, single | 8.6 / 8.7 / 8.9 | 8.5 / 10.5 / 11.0 | 8.2 / 8.6 / 9.4 |
| Older then newer | 15.7 / 16.3 / 17.2 | 15.0 / 25.2 / 25.6 | 15.1 / 15.3 / 17.1 |
| Pair, single | 43.7 / 52.0 / 70.9 | 532.6 / 752.1 / 754.7 | 11,327.0 / 11,632.8 / 11,643.7 |
| 100 ms disorder | 233.2 / 252.5 / 288.3 | 228.1 / 235.7 / 245.9 | 234.1 / 243.4 / 245.9 |
| 1 s | 435.8 / 441.8 / 466.8 | 430.2 / 461.6 / 465.7 | 454.6 / 479.1 / 491.8 |
| 5 s | 565.7 / 583.5 / 608.6 | 575.9 / 594.7 / 606.8 | 594.7 / 620.7 / 662.9 |
| 60 s | 437.1 / 457.1 / 463.3 | 2,060.9 / 2,421.3 / 2,681.6 | 1,520.1 / 1,676.2 / 1,712.5 |
| One near pivot | 69.4 / 82.0 / 96.4 | 708.3 / 730.7 / 732.4 | 8,148.1 / 8,670.8 / 8,839.6 |
| One near pivot + current | 343.1 / 361.1 / 364.2 | 986.9 / 1,101.7 / 1,171.5 | 8,404.1 / 8,599.3 / 8,647.8 |
| Uniform | 698.3 / 745.4 / 761.6 | 2,251.1 / 2,813.8 / 2,864.4 | 19,531.2 / 20,355.5 / 21,187.0 |
| Remove one near pivot | 11.4 / 12.1 / 12.2 | 127.8 / 162.1 / 169.9 | 4,871.0 / 5,578.5 / 5,595.9 |
| Remove uniform batch | 346.3 / 362.0 / 366.3 | 1,169.0 / 1,527.9 / 1,652.3 | 14,591.0 / 14,780.5 / 14,959.9 |
| Newer with growth | 25.9 / 27.3 / 27.8 | 728.4 / 969.1 / 990.0 | 37,513.6 / 40,564.0 / 41,260.1 |
| 100 successive updates | 33.1 / 49.3 / 3,130.9 | 30.1 / 42.1 / 5,051.8 | 34.6 / 45.5 / 38,128.7 |

Read times in ns per operation. Each sample averages 10,000 calls over a reproducible set of positions. The maximum is the slowest sample mean.

| Read (ns) | 100,000 | 1 million | 10 million |
| --- | --- | --- | --- |
| Random row | 2.673 / 3.267 / 3.268 | 4.661 / 4.872 / 6.326 | 11.966 / 13.297 / 16.268 |
| Find key | 96.464 / 101.955 / 103.163 | 181.959 / 216.856 / 238.084 | 597.287 / 631.253 / 636.471 |
| Resolve anchor | 95.801 / 100.361 / 100.667 | 180.918 / 220.461 / 233.742 | 584.712 / 699.246 / 756.526 |
| 100 rows at random start | 70.800 / 76.657 / 89.103 | 105.938 / 139.656 / 153.742 | 268.689 / 308.468 / 308.557 |
| 100 across pivot | 56.284 / 63.478 / 64.448 | 55.967 / 61.955 / 69.528 | 60.512 / 64.409 / 64.805 |

### Batch size and sorting

At one million rows, each batch models half a second of arrivals. Pairs run two successive batches of B. Times in µs.

| B | Events/s | Newer | Older | Older, single | Pair | Pair, single |
| --- | --- | --- | --- | --- | --- | --- |
| 100 | 200 | 0.3 / 0.3 / 0.3 | 0.2 / 0.3 / 0.3 | 455.9 / 707.4 / 828.6 | 0.5 / 0.5 / 0.6 | 474.5 / 686.8 / 871.6 |
| 1,000 | 2,000 | 1.5 / 1.6 / 1.6 | 1.5 / 1.7 / 2.3 | 472.7 / 810.3 / 924.4 | 3.1 / 3.2 / 3.2 | 463.5 / 716.8 / 794.9 |
| 5,000 | 10,000 | 7.4 / 7.6 / 7.6 | 7.6 / 7.6 / 9.5 | 503.6 / 840.3 / 916.8 | 15.0 / 25.2 / 25.6 | 532.6 / 752.1 / 754.7 |
| 10,000 | 20,000 | 14.7 / 17.8 / 29.9 | 14.8 / 15.2 / 24.2 | 700.1 / 1,114.2 / 1,409.2 | 30.2 / 31.1 / 53.8 | 581.8 / 1,008.6 / 1,048.1 |
| 100,000 | 200,000 | 159.1 / 183.6 / 184.6 | 154.2 / 172.2 / 176.4 | 1,159.7 / 1,573.9 / 1,613.1 | 325.0 / 406.0 / 494.5 | 1,457.0 / 2,005.8 / 2,091.2 |

The next table separates standalone sort, insertion of a presorted copy and end-to-end insertion of disordered input at one million rows. Each column is timed independently in µs. Presorted time includes checks, replay filtering, merge and destruction of the moved input. The last column counts old entries in the affected physical suffixes for that fixed sample.

| Input | B | Sort | Presorted insertion | Full insertion | Shifted |
| --- | --- | --- | --- | --- | --- |
| delay100 | 100 | 0.6 / 0.7 / 0.9 | 0.7 / 0.7 / 0.9 | 1.2 / 1.2 / 1.3 | 17 |
| uniform | 100 | 1.9 / 2.6 / 3.3 | 1,392.8 / 1,753.6 / 1,801.0 | 1,409.4 / 1,728.0 / 1,951.4 | 989,463 |
| delay100 | 1,000 | 26.4 / 29.9 / 30.0 | 9.3 / 10.3 / 10.8 | 26.8 / 36.9 / 42.4 | 170 |
| uniform | 1,000 | 38.1 / 39.4 / 40.9 | 1,539.6 / 1,919.3 / 1,978.8 | 1,606.4 / 1,825.6 / 1,976.5 | 997,373 |
| delay100 | 5,000 | 203.0 / 212.2 / 212.7 | 53.5 / 73.9 / 76.0 | 228.1 / 235.7 / 245.9 | 967 |
| delay1000 | 5,000 | 236.1 / 257.7 / 268.3 | 222.4 / 237.3 / 246.9 | 430.2 / 461.6 / 465.7 | 9,942 |
| delay5000 | 5,000 | 235.2 / 263.9 / 328.6 | 366.7 / 385.4 / 459.0 | 575.9 / 594.7 / 606.8 | 49,903 |
| delay60000 | 5,000 | 234.0 / 244.6 / 271.8 | 1,866.2 / 2,173.3 / 2,286.0 | 2,060.9 / 2,421.3 / 2,681.6 | 999,483 |
| mixed | 5,000 | 242.4 / 261.3 / 272.2 | 729.3 / 807.8 / 837.0 | 986.9 / 1,101.7 / 1,171.5 | 499,999 |
| uniform | 5,000 | 235.7 / 259.1 / 271.6 | 2,064.8 / 2,524.4 / 2,668.8 | 2,251.1 / 2,813.8 / 2,864.4 | 999,811 |
| delay100 | 10,000 | 447.4 / 480.3 / 492.6 | 104.7 / 136.1 / 146.6 | 499.2 / 517.7 / 519.2 | 1,975 |
| uniform | 10,000 | 524.9 / 595.6 / 857.9 | 2,682.9 / 3,644.0 / 3,644.9 | 3,118.8 / 3,978.6 / 4,426.0 | 999,814 |
| delay100 | 100,000 | 5,781.4 / 5,879.4 / 6,016.6 | 1,080.4 / 1,172.0 / 1,351.0 | 6,233.8 / 6,672.1 / 6,816.6 | 19,584 |
| uniform | 100,000 | 6,429.0 / 6,687.9 / 6,803.7 | 9,462.2 / 10,485.4 / 12,244.0 | 15,469.7 / 16,290.1 / 17,383.1 | 999,969 |

### Growth and memory

Starting from sorted N with exact capacity, 100 consecutive current batches of B grow one side. The three times cover all 100 updates in µs. Rare growth samples are shown as counts and maxima. Relocated counts sum the old sizes at capacity changes. The final column includes spare slots.

| N | B | All starts | Growths | Max growth (µs) | Relocated | End capacity (entries) |
| --- | --- | --- | --- | --- | --- | --- |
| 100,000 | 5,000 | 33.1 / 49.3 / 3,130.9 | 6 | 3,130.9 | 1,025,000 | 619,530 |
| 1,000,000 | 100 | 0.3 / 1.9 / 3,056.9 | 1 | 3,056.9 | 500,000 | 1,250,000 |
| 1,000,000 | 1,000 | 2.1 / 2.4 / 651.1 | 1 | 651.1 | 500,000 | 1,250,000 |
| 1,000,000 | 5,000 | 30.1 / 42.1 / 5,051.8 | 2 | 5,051.8 | 1,250,000 | 1,625,000 |
| 1,000,000 | 10,000 | 67.9 / 95.6 / 6,982.3 | 3 | 6,982.3 | 2,370,000 | 2,187,500 |
| 1,000,000 | 100,000 | 724.4 / 7,940.1 / 67,624.1 | 8 | 67,624.1 | 24,200,000 | 13,314,452 |
| 10,000,000 | 5,000 | 34.6 / 45.5 / 38,128.7 | 1 | 38,128.7 | 5,000,000 | 12,500,000 |

Steady runs prime both ends then erase the priming batches. The allocated column uses the observed sum of vector capacities. Combined columns assume the retained retrieval arrays contain exactly N entries in total, with no slack or provisional suffix. Add 16 bytes per extra retrieval slot. Peak RSS is the cumulative process high-water mark from Linux getrusage through the indicated scale. It includes benchmark inputs, baselines and allocator retention. The benchmark runs without Tab or event bodies.

| N | Logical MiB | Allocated MiB | Both logical MiB | Allocated + retrieval MiB | Peak RSS MiB |
| --- | --- | --- | --- | --- | --- |
| 100,000 | 1.53 | 2.29 | 3.05 | 3.81 | 18.22 |
| 1,000,000 | 15.26 | 22.89 | 30.52 | 38.15 | 286.27 |
| 10,000,000 | 152.59 | 228.88 | 305.18 | 381.47 | 348.73 |

For B = 5,000 the moved batch payload is 80,000 bytes (at B = 100,000 it is 1,600,000). Copying a borrowed range temporarily adds that payload before any spare slots. Sorting uses stack space. The merge needs no third array. At ten million rows the first one-sided growth temporarily needs about 267 MiB of vector space (two old five-million sides plus the new 7.5-million side), before input, retained retrieval arrays, bodies and allocator overhead. Process RSS depends on pages touched.

### Implications for the desktop viewer

At ten million rows the 5,000-entry historical extension dropped from
10.87 ms for a single vector to 7.5 µs with two primed sides. A pair
fell from 11.33 ms to 15.1 µs. Current-only appends cost about 8 µs
for either representation. Repeated runs reuse the same positions,
so cache warmth matters. The sustained series touches fresh memory.
For the small index with 60 s of jitter, many arrivals actually predate
the oldest event, so delay alone does not predict cost.

The adverse cases matter to Qt. At ten million rows one insertion by
the pivot shifted 4,999,999 entries and took up to 8.84 ms. Uniform
insertion shifted 9,999,133 entries and reached 21.19 ms. One-sided
growth reached 41.26 ms. The largest sustained growth pause was 67.62 ms
starting from one million with B = 100,000 and ending at eleven million.
Initial construction peaked at 111.41 ms. A 500 ms refresh interval
still allows a single mutation to exceed a 16.7 ms frame budget.

Batch accepted entries before presentation, retain one stable anchor
and bound viewport copies. Measure end-to-end UI latency, including
page preparation and row invalidation, when evaluating the initial
[worker placement](adr/0032-viewer-snapshots.md).
Budget capacity and simultaneous copies per tab. Revisit a blocked
index through architectural review if frequent broad disorder, repeated
interior deletions, address-space pressure or relocation pauses dominate
real usage. There is no measured reason here to complicate ordinary
outward appends with raw storage or special movement primitives.
