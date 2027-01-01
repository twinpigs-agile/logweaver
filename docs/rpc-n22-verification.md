# N2.2 event index verification

[ADR 0027](adr/0027-event-index-timestamps.md) changes the lightweight
index. The [executor](weaveql-query-execution.md), [SQL](weaveql-sql-generation.md)
and [RPC](rpc-protocol.md) contracts describe the current representation.
The [N2](rpc-n2-verification.md) and [N2.1](rpc-n21-verification.md)
measurements used the earlier ID-only representation.

## Correctness

The [native tests](../tests/query/test_execution.cpp), [viewer tests](../tests/rpc/viewer.cpp),
[session tests](../tests/rpc/multi.cpp) and [wire fixture](../tests/rpc/client.cpp)
use synthetic records in private SQLite databases. Network calls use only
127.0.0.1 and OS-assigned ports.

| Cases | Evidence |
| --- | --- |
| A, C, H–K, P | OriginalTimeNeverPositionsAPage reads (101, 1100), (102, 1300), (103, 1500) with a three-entry limit and lookahead. Position 103 resumes at (104, 1200), ending at (105, 1600). Descending reverses the ID sequence. With H = 105, the next interval accepts (106, 0) and confirms 108 only after exhaustion. Every pair is compared with a full lookup. |
| B, D–G, I, L | OriginalTimestampsSurviveDeliveryAndRetention checks both directions, tied maxima and an increment with INT64_MIN, 0, −1, −1. The native receiver owns these values after return. The real daemon fixture also compares each delivered time and ID against its event. |
| M, U, V | InterruptResumeAndReplace verifies both prefixes across reconnect with a navigation predicate, parameter and fixed clock. DualRecoveryRetentionAndInvalidation and IndependentPagesAndRefresh exercise independent cancellation, fixed bounds, gaps and retry. The 500 ms default remains in force. |
| N, O, W | The two-process fixture compares native and RPC pairs across five-entry chunks and three-entry blocks. It checks an empty finish, single and multiple blocks, deferred acceptance, rejected callbacks and a structured execution error after a prefix. No failed page commits. |
| Q–S | Viewport lookup, reordered completions, shared immutable bodies and eviction retain database and ID keys. A deleted ID 4 has no body on a cold lookup, yet the entry still contains 1200 and another tab retains the earlier body. |
| T | IndexReservation checks the default and small limits, owning handoff, cancellation release and a one-byte admission shortfall. Existing connection and total budget tests also passed. |

The optional [Python probe](../scripts/rpc_python.py) read 32 pairs,
including both signed limits, zero and −1. It compared the received IDs
and nanoseconds with full events, requesting the oversized ID 4 alone.
Observer, missing and duplicate positions, attachment, callback order,
failure and cancellation checks remained active.

Using the N2.1 and N2.2 Linux Release fixture binaries in both mixed
directions produced “Requested interface not implemented” at the first
reader call. The [new reader identity](rpc-protocol.md#evolution)
prevents a missing timestamp from reaching an index. Standalone old
blocks have no supported interchange contract.

## SQLite plans

The [generator](../src/query/sqlitegenerator.cpp) adds m.utc_ns to the
outer projection. The [reader](../src/query/sqliteexecutor.cpp) checks
two INTEGER columns and a positive ID in the existing statement. There
are no extra payload fetches or timestamp queries. Schema v5, mapped
storage v8 and the logging interfaces are unchanged.

W43_H_CoverageAndSourceIdentity compares EXPLAIN QUERY PLAN text for
both projections against 2,048 rows, restricting the ID range, lower
time and severity, with ASC and DESC. Both use SEARCH with COVERING INDEX
events_cover and no temporary sort. The [SQL benchmark](../scripts/benchmark_sqlite.sh)
ran the native layout on 10,000 small events with SQLite 3.53.4. Fresh
Q1, Q2, Q4, Q5 and Q6 use events_cover for the outer search. Q3 uses
events_utc_ns and a temporary B-tree for ingestion order. Q7 through Q10
use the integer primary key. Planner decisions depend on the query and data.

## Delivery budget

For the default 8,192 native entries, 4,096 per block and eight pushes
between fences, one native chunk costs 131,072 bytes and one block
65,536. The [reservation](../src/rpc/worker.hpp) includes native storage,
one pending assembly block and two copies for each outstanding block
plus finish. It charges 1,376,256 payload bytes and 8,192 fixed bytes
before input, up from 401,408 combined. This is conservative even
when a drain already released earlier calls. The per-connection and
aggregate limits remain 64 and 256 MiB. Validated maxima keep products
within uint64_t. The pool rejects total budgets above PTRDIFF_MAX.

The client owns one 16-byte trivially copyable pair per position in each
range. The receiver can also hold a decoded block and a pending handoff.
Vector slack, growth during reallocation, cached bodies, viewport IDs and
external owners are additional memory. A million entries require 16,000,000
logical bytes. Timestamp metadata alone never triggers a body read.

## Release measurements

The [loopback driver](../scripts/rpc_fixture.py) and [timed client](../tests/rpc/client.cpp)
ran under WSL2 Linux x64 GCC 13.3 Release with Cap’n Proto 1.6.1.
For each version, shuffle the Cartesian product of 10k, 100k and 1M
rows, blocks of 1,000, 4,096, 8,192 and 16,384 and short then mixed
messages with Python Random(2027). Call run with series-short or
series-mixed for each case. Each case uses fresh processes and a new
database. Short messages contain 48 bytes. Mixed uses 80, 1,024 every
tenth and 8,192 every 200th. Row two contains an embedded zero and row
one has a 1 MiB attachment. The first trial warms up, then five trials
alternate native-first and RPC-first. No cache flush or timing threshold.
Compare the pre-change N2.1 binaries and the updated pair using the same
driver settings. Runs were sequential, so small differences can reflect
machine load. Maxima describe only these five measurements.

Native time includes retrieval and building the index from an analyzed
query. RPC includes text analysis, SQL, transmission, decoding and client
storage. First measures callback entry. Visible measures a separate
query through decoding its first 100 full bodies while the first block
is held. Two measures elapsed time for both concurrent clients. Rates
are millions of entries per second at median RPC time.

### Selection and first display

Times are median/maximum milliseconds over the warm trials. Old means
N2.1. New means N2.2. First, visible, rate and two clients refer to N2.2.

| Rows | Mix | Block | Native old | Native new | RPC old | RPC new | M/s | First | Visible 100 | Two clients |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 10,000 | mixed | 1,000 | 1.87/2.07 | 2.28/2.30 | 2.59/2.89 | 3.09/3.70 | 3.24 | 2.21/2.76 | 2.95/3.18 | 3.30/3.51 |
| 10,000 | mixed | 4,096 | 1.88/1.93 | 2.39/2.47 | 2.27/2.31 | 2.92/3.17 | 3.43 | 2.27/2.49 | 2.97/3.31 | 3.15/3.17 |
| 10,000 | mixed | 8,192 | 1.82/2.16 | 2.30/2.61 | 2.27/2.32 | 2.75/3.04 | 3.63 | 2.11/2.43 | 2.90/3.51 | 3.15/3.40 |
| 10,000 | mixed | 16,384 | 1.86/2.15 | 2.30/2.31 | 2.28/2.55 | 2.93/3.05 | 3.41 | 2.73/2.77 | 3.41/3.43 | 3.21/3.31 |
| 10,000 | short | 1,000 | 1.78/1.95 | 2.32/2.64 | 2.61/2.95 | 3.15/3.37 | 3.18 | 2.23/2.26 | 2.88/3.24 | 3.30/3.72 |
| 10,000 | short | 4,096 | 1.83/1.91 | 2.28/2.32 | 2.27/2.51 | 2.86/2.92 | 3.49 | 2.21/2.30 | 3.02/3.06 | 3.20/3.33 |
| 10,000 | short | 8,192 | 1.91/3.43 | 2.30/2.43 | 3.50/4.06 | 2.80/3.06 | 3.57 | 2.21/2.41 | 3.01/3.09 | 3.31/3.70 |
| 10,000 | short | 16,384 | 1.86/2.02 | 2.24/2.35 | 2.33/2.39 | 2.90/2.94 | 3.45 | 2.61/2.63 | 3.57/3.81 | 3.16/3.51 |
| 100,000 | mixed | 1,000 | 18.02/18.18 | 21.75/22.16 | 22.52/22.97 | 28.43/29.20 | 3.52 | 2.27/2.30 | 3.02/3.17 | 30.07/30.91 |
| 100,000 | mixed | 4,096 | 19.59/34.23 | 22.25/30.64 | 23.91/28.26 | 25.35/28.93 | 3.94 | 2.28/2.76 | 3.08/3.37 | 26.89/27.07 |
| 100,000 | mixed | 8,192 | 17.85/21.56 | 23.35/26.71 | 19.61/20.03 | 25.78/26.65 | 3.88 | 2.29/2.76 | 3.26/4.62 | 27.95/33.33 |
| 100,000 | mixed | 16,384 | 18.69/18.97 | 21.89/26.25 | 19.92/20.56 | 26.23/26.49 | 3.81 | 4.23/4.69 | 5.25/6.73 | 27.46/32.05 |
| 100,000 | short | 1,000 | 17.26/67.72 | 21.85/22.51 | 23.90/24.94 | 27.88/27.90 | 3.59 | 2.19/2.35 | 2.86/2.93 | 29.87/30.62 |
| 100,000 | short | 4,096 | 17.97/18.08 | 24.44/26.49 | 19.73/19.94 | 26.33/28.25 | 3.80 | 2.35/2.39 | 3.05/3.38 | 27.08/27.20 |
| 100,000 | short | 8,192 | 17.70/20.97 | 24.18/24.97 | 19.23/19.41 | 26.87/27.40 | 3.72 | 2.33/2.46 | 3.15/3.54 | 26.89/27.48 |
| 100,000 | short | 16,384 | 17.37/17.69 | 22.31/22.99 | 19.59/19.80 | 25.21/26.09 | 3.97 | 4.35/4.64 | 5.29/5.38 | 25.72/26.64 |
| 1,000,000 | mixed | 1,000 | 177.79/179.97 | 218.31/222.91 | 218.10/220.17 | 283.18/297.33 | 3.53 | 2.49/2.70 | 3.46/3.95 | 294.02/303.29 |
| 1,000,000 | mixed | 4,096 | 179.36/186.48 | 214.09/221.15 | 200.96/206.90 | 248.56/253.20 | 4.02 | 2.26/2.36 | 3.23/3.27 | 250.78/253.89 |
| 1,000,000 | mixed | 8,192 | 223.86/243.80 | 232.94/239.79 | 240.22/269.07 | 259.29/262.39 | 3.86 | 2.40/2.45 | 3.37/3.85 | 258.44/288.09 |
| 1,000,000 | mixed | 16,384 | 172.33/177.68 | 217.66/283.25 | 195.36/203.24 | 257.62/267.09 | 3.88 | 4.50/4.80 | 5.53/5.84 | 255.57/275.25 |
| 1,000,000 | short | 1,000 | 186.95/192.45 | 217.08/235.63 | 216.65/225.47 | 278.31/286.55 | 3.59 | 2.32/2.40 | 3.15/3.32 | 284.32/292.76 |
| 1,000,000 | short | 4,096 | 171.02/176.32 | 231.10/233.70 | 192.50/196.40 | 265.06/312.11 | 3.77 | 2.51/2.68 | 3.29/3.34 | 265.13/282.45 |
| 1,000,000 | short | 8,192 | 173.86/232.56 | 220.40/224.34 | 193.97/213.36 | 259.68/261.61 | 3.85 | 2.31/2.52 | 3.30/3.50 | 259.11/261.58 |
| 1,000,000 | short | 16,384 | 174.40/176.37 | 216.15/234.04 | 189.83/195.89 | 249.26/259.32 | 4.01 | 4.23/4.43 | 5.24/5.38 | 249.11/287.05 |

### Transport and storage

Linux TCP_INFO byte deltas on the first socket cover only the standalone
selection, including RPC framing and callbacks. RX is server to client.
TX is client to server. Byte and capacity columns use warm medians.
Capacity is allocated element storage in one materialized client vector.
Copy measures cumulative receiver time decoding and appending entries
in ms, median/maximum. Peak is the server's concurrent reserved bytes
over the entire case, including body reads and delayed receivers.
It differs from the per-query budget and from RSS.

| Rows | Mix | Block | RX old | RX new | TX new | Capacity old | Capacity new | Copy old | Copy new | Peak new |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 10,000 | mixed | 1,000 | 81,680 | 161,920 | 1,032 | 131,072 | 262,144 | 0.03/0.04 | 0.07/0.08 | 37,753,240 |
| 10,000 | mixed | 4,096 | 80,664 | 160,688 | 456 | 131,072 | 262,144 | 0.03/0.04 | 0.08/0.09 | 31,131,584 |
| 10,000 | mixed | 8,192 | 80,512 | 160,528 | 384 | 131,072 | 262,144 | 0.03/0.03 | 0.08/0.09 | 33,621,952 |
| 10,000 | mixed | 16,384 | 80,360 | 160,368 | 312 | 131,072 | 262,144 | 0.03/0.05 | 0.11/0.14 | 38,602,688 |
| 10,000 | short | 1,000 | 81,680 | 161,920 | 1,032 | 131,072 | 262,144 | 0.03/0.04 | 0.07/0.13 | 37,753,240 |
| 10,000 | short | 4,096 | 80,664 | 160,688 | 456 | 131,072 | 262,144 | 0.03/0.05 | 0.08/0.09 | 31,131,584 |
| 10,000 | short | 8,192 | 80,512 | 160,528 | 384 | 131,072 | 262,144 | 0.03/0.03 | 0.07/0.07 | 33,621,952 |
| 10,000 | short | 16,384 | 80,360 | 160,368 | 312 | 131,072 | 262,144 | 0.05/0.09 | 0.17/0.18 | 38,602,688 |
| 100,000 | mixed | 1,000 | 815,152 | 1,617,552 | 8,304 | 1,048,576 | 2,097,152 | 0.62/0.86 | 0.72/1.32 | 37,753,240 |
| 100,000 | mixed | 4,096 | 804,344 | 1,604,544 | 2,256 | 1,048,576 | 2,097,152 | 0.33/0.37 | 0.83/1.44 | 31,131,584 |
| 100,000 | mixed | 8,192 | 802,296 | 1,602,400 | 1,248 | 1,048,576 | 2,097,152 | 0.31/0.57 | 0.87/0.99 | 33,621,952 |
| 100,000 | mixed | 16,384 | 801,272 | 1,601,328 | 744 | 1,048,576 | 2,097,152 | 0.38/0.59 | 0.77/1.23 | 38,602,688 |
| 100,000 | short | 1,000 | 815,152 | 1,617,552 | 8,304 | 1,048,576 | 2,097,152 | 0.35/0.95 | 0.81/1.49 | 37,753,240 |
| 100,000 | short | 4,096 | 804,344 | 1,604,544 | 2,256 | 1,048,576 | 2,097,152 | 0.34/0.60 | 0.77/1.50 | 31,131,584 |
| 100,000 | short | 8,192 | 802,296 | 1,602,400 | 1,248 | 1,048,576 | 2,097,152 | 0.29/0.54 | 0.78/1.22 | 33,621,952 |
| 100,000 | short | 16,384 | 801,272 | 1,601,328 | 744 | 1,048,576 | 2,097,152 | 0.36/0.60 | 0.86/1.54 | 38,602,688 |
| 1,000,000 | mixed | 1,000 | 8,150,096 | 16,174,096 | 81,168 | 8,388,608 | 16,777,216 | 2.89/3.01 | 7.86/19.24 | 37,753,240 |
| 1,000,000 | mixed | 4,096 | 8,040,792 | 16,042,768 | 20,040 | 8,388,608 | 16,777,216 | 5.90/7.94 | 7.33/7.50 | 31,131,584 |
| 1,000,000 | mixed | 8,192 | 8,020,568 | 16,021,568 | 10,176 | 8,388,608 | 16,777,216 | 3.05/6.34 | 13.57/18.84 | 33,621,952 |
| 1,000,000 | mixed | 16,384 | 8,010,400 | 16,010,912 | 5,208 | 8,388,608 | 16,777,216 | 3.02/6.08 | 8.05/14.42 | 38,602,688 |
| 1,000,000 | short | 1,000 | 8,150,096 | 16,174,096 | 81,168 | 8,388,608 | 16,777,216 | 3.15/9.81 | 8.18/19.56 | 37,753,240 |
| 1,000,000 | short | 4,096 | 8,040,792 | 16,042,768 | 20,040 | 8,388,608 | 16,777,216 | 5.41/8.06 | 10.38/14.77 | 31,131,584 |
| 1,000,000 | short | 8,192 | 8,020,568 | 16,021,568 | 10,176 | 8,388,608 | 16,777,216 | 5.31/7.49 | 13.20/13.54 | 33,621,952 |
| 1,000,000 | short | 16,384 | 8,010,400 | 16,010,912 | 5,208 | 8,388,608 | 16,777,216 | 3.10/5.62 | 8.07/13.17 | 38,602,688 |

### Encoding and interpretation

Standalone in-memory QueryBlock trials from the 1M short cases exclude
the RPC envelope and origin. Fill covers list construction. Flat covers
flattening and reading the root size. Times are median/maximum µs.
This isolates a codec example. Actual RPC work overlaps with SQLite,
copying and transport, so subtracting native time from total time
cannot isolate network latency.

| Block | Flat bytes old | Flat bytes new | Fill old | Fill new | Flat old | Flat new |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1,000 | 8,032 | 16,056 | 1.82/2.13 | 9.25/10.16 | 0.30/0.40 | 0.60/0.60 |
| 4,096 | 32,816 | 65,592 | 6.62/7.02 | 27.44/44.67 | 0.88/0.90 | 1.44/2.02 |
| 8,192 | 65,584 | 131,128 | 9.91/15.61 | 50.07/52.63 | 1.50/7.41 | 2.98/3.38 |
| 16,384 | 131,120 | 262,200 | 15.83/18.82 | 94.16/102.58 | 2.75/2.81 | 6.83/28.79 |

For 1M mixed events at 4,096, the native median increased from 179.36
to 214.09 ms and RPC from 200.96 to 248.56 ms (+24%). The corresponding
short-message RPC medians were 192.50 and 265.06 ms (+38%). The [original
N2 run](rpc-n2-verification.md#selection-and-delivery-measurements)
reported 201.53 and 205.71 ms respectively. The increase in native time
already includes the second SQLite integer, its representation check and
the wider client index. Transport bytes nearly doubled. For 245 blocks
at 1M, median RX grew from 8,040,792 to 16,042,768 bytes while capacity
grew from 8,388,608 to 16,777,216. Peak reservations for the full case
grew from 29,165,504 to 31,131,584 bytes.

Keep 4,096 entries per physical block, 8,192 per native chunk and eight
pushes per fence. At 1M the 1,000-entry blocks took 278–283 ms. Blocks of
16,384 improved the short-message median but delayed the first 100 bodies
to 5.24–5.53 ms versus 3.23–3.29 ms at 4,096. Blocks of 8,192 were slightly
faster on short messages and slower on mixed while doubling block storage.
The data do not justify increasing the aggregate budgets.

### Incremental and viewport work

The [headless benchmark](../tests/rpc/measure.cpp) used the same Release
build with one million short messages, the default block size and explicit
incremental starts. Publication excludes SQLite commit and the 500 ms
automatic scheduling interval. The cold viewport uses previously uncached
events. OS and SQLite caches can be warm. Times are median and nearest-rank
p95 in µs. Compare the [N2.1 measurements](rpc-n21-verification.md#focused-linux-release-measurements).

| Operation | Trials | N2.1 median/p95 | N2.2 median/p95 |
| --- | ---: | ---: | ---: |
| Increment of 128 entries | 100 | 291.54/372.22 | 374.08/515.69 |
| Publication to observer | 100 | 84.60/134.07 | 138.48/186.59 |
| Cold 100 bodies | 100 | 624.21/706.27 | 612.24/727.31 |
| Cached 100 | 100 | 8.24/8.99 | 9.13/10.52 |
| Half cached | 100 | 383.50/474.04 | 386.34/462.42 |
| Second tab reuse | 100 | 5.05/6.16 | 5.56/5.76 |
| Slide by ten | 500 | 216.76/263.85 | 213.59/273.84 |

Publication carries no index entries. Variation there indicates background
timing noise. The separate process fixture also timed a second uncached
100-event lookup during delivery without the viewer cache. For 1M and
4,096 the median/maximum was 0.69/0.91 ms short and 0.74/0.86 ms mixed.

The tab grew history in ten logical pages. The allocated vector held
16,393,216 bytes for 1M historical entries and 262,144 bytes for 12,800
arrivals. The allocation pattern differs from the standalone receiver.
The cache ended at 4,096 bodies and 1,744,896 estimated bytes.

## Regression matrix

The [N2 build configurations](rpc-n2-verification.md#reproduction)
were reused. CTest counts include the existing Rpc.ConversionAndWorkers
entry, now containing 20 GoogleTests. Each full build includes the real
daemon and two-process loopback tests. The initial reservation test
used a second server with the same publisher and correctly hit the
one-service-per-generation check. It now gives the second server its
own publisher. The initial Python batch containing ID 4 exceeded the
ordinary byte limit. The final probe exercises the single-event allowance.

| Configuration | CTest passed / total |
| --- | ---: |
| Windows MinGW x64 Debug | 535 / 535 |
| Windows MinGW x64 Release | 535 / 535 |
| Windows MSVC x86 Release | 535 / 535 |
| Windows x86 portable client | 310 / 310 |
| Linux x64 GCC Debug | 540 / 540 |
| Linux x64 GCC Release | 540 / 540 |
| Linux x64 GCC ASan | 540 / 540 |
| Linux x64 GCC UBSan | 540 / 540 |
| Total | 4,075 / 4,075 |

No skipped cases. Separate Windows and Linux client-only builds disable
SQLite, the daemon and RPC. Neither archive pair referenced SQLite, KJ
or Cap’n Proto symbols in nm output. A Windows daemon built without RPC
and Linux RPC libraries built without daemon or tests. The updated native
execution example passed a C++20 syntax check. The Windows Python probe
remains optional. No macOS or graphical viewer run. Only the x64 Linux
Release measurements support the performance observations here.

The [future table](viewer-design.md#chronological-presentation) will use
only (utc_ns, ingestion_id) order. New pages may insert rows anywhere.
Choosing a data structure and implementing chronological navigation
across incomplete selections remain open. There is no chronological
sort or merge in this release. The [viewport verification scenarios](viewer-navigation.md#future-viewport-verification)
are requirements for future graphical testing. The headless checks above
do not establish visual stability.
