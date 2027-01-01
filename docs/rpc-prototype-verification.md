# N1 verification of native local query RPC

**Decision.** Adopt Cap’n Proto serialization and two-party RPC for the
native path, with caller-owned query state. The [protocol](rpc-protocol.md)
includes the complete interfaces and limits. Five observations support
[ADR 0023](adr/0023-local-capnp-rpc.md) and [ADR 0024](adr/0024-client-owned-rpc-pages.md).

- A pending streaming handler delayed later callbacks to that receiver.
  Other operations on the same connection made progress.
- Neither a rejected push nor a late SQLite failure reported page success.
- Continuation survived reconnection. Another database rejected it.
- The client retrieved visible rows while a large selection was pending.
- The existing logging client still builds independently.

The experiment covers two cooperating processes using fresh data on
explicit IPv4 loopback. It gives no assurance about external deployment,
untrusted peers, mixed-version clients or production load.

**Historical scope.** This report describes the N1 checkout. N2 moved
the schema and adapters to src/rpc, embedded the optional server and
[remeasured the viewer path](rpc-n2-verification.md). The N1 visible
request used an existing native comparison vector. Its first-visible
number did not measure acceptance of the corresponding RPC IDs.

## Reproducing the build

The [official distribution](https://capnproto.org/install) supplies
[Cap’n Proto C++ 1.6.1](https://capnproto.org/capnproto-c++-1.6.1.tar.gz)
including KJ, capnp, capnpc-c++ and standard schemas. The archive used here
had SHA-256 `7df1c88ff3923b90355186751f6cbe0a4720965229c86602ab2dc24dd0e7ac50`.
The [ConanCenter recipe](https://conan.io/center/recipes/capnproto) search
with Conan 2.36.0 reached 1.5.0 during evaluation. We used an exact upstream
CMake package in a private prefix. This leaves the existing Conan dependency
graph unchanged. No downloaded sources or generated files belong in Git.

Example for a native Ninja build from the repository root, with the
archive extracted under build and the project's SQLite3 and GTest CONFIG
packages already on the CMake search path. Use the appropriate Conan
toolchain or set SQLite3_DIR and GTest_DIR for the final configure step.

```sh
cmake -G Ninja -S build/capnproto-c++-1.6.1 -B build/capnp-tools \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DBUILD_SHARED_LIBS=OFF \
  -DWITH_OPENSSL=OFF -DWITH_ZLIB=OFF -DCMAKE_INSTALL_PREFIX="$PWD/build/n1pkg"
cmake --build build/capnp-tools --target install -j 4
cmake -G Ninja -S . -B build/n1 -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=ON -DLOGWEAVER_BUILD_SQLITE_QUERY=ON \
  -DLOGWEAVER_BUILD_RPC_TESTS=ON -DCapnProto_DIR="$PWD/build/n1pkg/lib/cmake/CapnProto"
cmake --build build/n1 -j 4
ctest --test-dir build/n1 --output-on-failure
python3 scripts/rpc_fixture.py build/n1/logweaver-rpc-test-server build/n1/logweaver-rpc-test-client --measure
```

Use separate build trees per ABI and configuration. On Windows select
MinGW or the x86 MSVC developer environment for both builds, use the
matching package paths, `python` and executable suffixes. The
[build module](../cmake/RpcTests.cmake) requires C++20 project targets
(KJ declares C++17), Threads and Python 3.9+ for the fixture. It imports
CapnProto::capnp-rpc with capnp, kj-async and kj. The native schema
compiler and C++ plugin generate reader.capnp.h and reader.capnp.c++
in the binary directory. Ninja lists [reader.capnp](../src/rpc/reader.capnp)
as the custom command input for both outputs. Keep the standard imports
including stream.capnp and c++.capnp available. Cross-builds would need
runnable host tools and matching target libraries.

We linked static Release libraries including in MinGW Debug. Match compiler,
architecture and CRT. Shared builds would require deploying compatible
runtime libraries and testing their loader paths and symbol visibility.
Neither dynamic distribution nor macOS was verified. On macOS use a
matching Apple Clang/libc++ C++20 configuration, check the selected SDK
and deployment target, and test arm64 and x86_64 separately with native
tools. Linux TCP counters are optional benchmark instrumentation.

## Regression results

SQLite 3.53.4 was used for the RPC matrix. Windows used CMake 4.4.2 and
Python 3.14.7 for the fixture. Linux ran under WSL2 Ubuntu 24.04 with CMake
3.28.3 and Python 3.12.3. The [Conan file](../conanfile.txt) pins GoogleTest
1.18.0. Some existing configurations supply 1.14.0 directly.

| Configuration | GoogleTest | Passed / total |
| --- | --- | --- |
| Windows x64 MinGW GCC 15.2.0 Debug | 1.18.0 | 533 / 533 |
| Windows x64 MinGW GCC 15.2.0 Release | 1.14.0 | 533 / 533 |
| Windows x86 MSVC 19.51.36260 Release with SQLite | 1.14.0 | 533 / 533 |
| Windows x86 existing portable suite without SQLite or RPC | 1.14.0 | 310 / 310 |
| Linux x64 GCC 13.3 Debug | 1.14.0 | 538 / 538 |
| Linux x64 GCC 13.3 Release | 1.14.0 | 538 / 538 |
| Linux x64 GCC 13.3 Debug ASan | 1.14.0 | 538 / 538 |
| Linux x64 GCC 13.3 Debug UBSan | 1.14.0 | 538 / 538 |

The sanitizer configurations instrument project code separately with
`-fsanitize=address` or `-fsanitize=undefined`, no recovery, frame pointers
and non-PIE executables. External Release libraries were not rebuilt with
sanitizers. The MSVC result represents real x86 execution on Windows.
Windows MSVC x64, native macOS and cross-language RPC remain unverified.

Separate Windows and Linux Release client builds succeeded with
BUILD_TESTING, LOGWEAVER_BUILD_DAEMON and LOGWEAVER_BUILD_SQLITE_QUERY
off and CapnProto package discovery disabled. The normal Windows Release
daemon configuration built with testing and RPC off. Its Ninja rules had
no LOGWEAVER_STORAGE_TESTING, LOGWEAVER_FAULT_INJECTION, Cap’n Proto or KJ
dependency. The optional targets have no install rules. No public headers,
logging ABI, executor, schema v5, mapped storage v8 or daemon entry point changed.

## Functional evidence

CTest registers [Rpc.ConversionAndWorkers](../tests/rpc/unit.cpp) and
[Rpc.Loopback](../scripts/rpc_fixture.py). The latter starts the
[server](../tests/rpc/server.cpp) and [client](../tests/rpc/client.cpp).
Failure propagates via process exit. The fixture deletes its temporary
directory after shutting down the processes. Timeouts detect hangs.
No performance threshold controls success.

| Case | Check and outcome |
| --- | --- |
| A | Three sequential connections, bootstrap, native state equality, server exit and fresh fixture isolation passed. |
| B | Native conversion and binding covered all eleven scalars, signed limits, nanoseconds, UUID halves, nullable text, empty binary/list, tuple list, UTF-8 with NUL and mixed-case names. RPC event equality included zero, negative and unavailable source offsets. |
| C | Empty, one-, two- and multi-block pages, gap at 3, limits 1/3/4/6/7/39/40, lookahead, origin presence and native ascending IDs passed. Directional searches around 6 returned 5 and 7. |
| D | Explicit gates held callbacks 1, 2 and 3 of a three-block page. Another receiver completed. Callback rejection and late native failure both prevented successful completion. |
| E | Rebound identical parameter values, original clock, UTC offset and H survived page changes. Increment (40,45] resumed after 42 despite arrival 46. Earlier occurrence times, empty interval and filtered exhaustion through 46 passed. |
| F | Compared native slots and complete payloads, including empty input, arbitrary order, duplicates, holes and a 1.1 MB message. 1,000 positions succeeded. 1,001, excess distinct native data and four copies of the large event failed without a partial list. Only attachment metadata was delivered. |
| G | Native bytes, offsets and totals agreed for small, empty, capped, middle, final and end ranges. Invalid offset and deleted row produced distinct errors. |
| H | Validated all 38 [tutorial programs](weaveql-examples.md) with declarations as needed. Incomplete UTF-8 source and navigation matched native diagnostics. Reserved NOW declaration and missing binding failed. |
| I | During a blocked callback a second selection, complete event lookup, range, validation and state calls all completed. |
| J | A delayed receiver resumed in order. Bounded push groups and a single native chunk per page limit staging. Worker postconditions check autocommit and no retained statement before return. |
| K | Dropped a call before first delivery, cancelled with a pending push, reused a saturated query slot and completed the unaffected query. Latches verified queued and running SQL cancellation separately. |
| L | Disconnected during an active callback and subscription. Server teardown released both. Saved history resumed after reconnect and a different UUID returned mismatch before delivery. |
| M | Concurrent observers saw initial state. One held at 40 received 45 next. After explicit unsubscribe it missed 46. The fixture also released a subscription and disconnected with one live. |
| N | Deleted selected ID 2. Duplicate lookups returned missing slots, attachment read failed and historical selection resumed at 4 through the original 40. |

### Ordering, pacing and failure

The [streaming overview](https://capnproto.org/news/2020-04-23-capnproto-0.8.html)
and the tested 1.6.1 sources explain the observed behavior.

1. [LocalClient::callInternal](https://github.com/capnproto/capnproto/blob/v1.6.1/c%2B%2B/src/capnp/capability.c%2B%2B#L864)
   attaches BlockingScope to the streaming handler's returned promise.
   Calls on this capability queue until release. A rejected stream records
   brokenException for subsequent calls, including ordinary calls.
2. [WindowFlowController](https://github.com/capnproto/capnproto/blob/v1.6.1/c%2B%2B/src/capnp/rpc.c%2B%2B#L3718)
   allows progress when bytes in flight are within the largest message or
   below the window plus that size. The [two-party window](https://github.com/capnproto/capnproto/blob/v1.6.1/c%2B%2B/src/capnp/rpc-twoparty.c%2B%2B#L260)
   can use the socket send buffer. Readiness alone gives no fixed callback
   count or proof of application acceptance.
3. The ordinary drain bounds groups at eight. The ordinary finish also
   waits behind earlier handlers. Query awaits its reply. While each gate
   was closed the test drove independent RPCs, polled the pending query,
   checked the exact callback count and accepted prefix, then released
   the gate. The full ordered nine-ID result and exactly one finish followed.
   This tests a pending final acknowledgment as well as earlier pushes.
4. A rejection at push two left three accepted IDs and no finish. A
   synthetic SUM overflow after earlier native chunks yielded a structured
   error with a nonempty prefix and no finish. The normal functional run
   recorded 65 pushes and three periodic drains on the first connection.
   All three sessions ended with zero active pages and observers.

### Cancellation and scope of cleanup

The [C++ cancellation annotation](https://github.com/capnproto/capnproto/blob/v1.6.1/c%2B%2B/src/capnp/c%2B%2B.capnp)
allows the server promise to be destroyed. The client first occupied
both slots with suspended handlers and confirmed refusal of a third query.
Dropping one pending question admitted a replacement before releasing the
other handler. The other selection succeeded. This establishes logical
slot reuse. It cannot show exactly when remote work stopped.

A separate one-worker test blocks in SQLite's progress handler, fills
the queue, confirms overflow, drops both promises and releases the latch.
It checks an interrupt, a discarded result, one skipped job and success
on the same reader. The immediate pre-delivery drop cannot guarantee
whether work started. Disconnect tests exercise session teardown with
pending work. No process was forcibly stopped to simulate normal shutdown.
The prototype has no standalone production shutdown or notification service.

## Release measurements

One WSL2 Linux x64 run on AMD Ryzen 7 3700X, optimized GCC build, ordinary
unpacked RPC. Each row/block combination starts new processes and a new
synthetic database. Setup and seeding are excluded. Native execution runs
first using a separate connection, preanalyzed predicate, 8,192-ID chunks
and vector accumulation. RPC includes analysis, worker dispatch, SQLite,
conversion, loopback delivery, copying and acknowledgment. The first
remote query can pay lazy initialization costs. These are wall-clock
samples, not percentiles or a controlled estimate of RPC overhead.

### Selection

All times below are milliseconds. Connect includes address parsing,
connection and local bootstrap creation before a confirmed remote reply.
State is the mean of 40 round trips including the first. First marks entry
to the initial receiver callback. Copy sums client ID appends, including
vector growth. Rate is millions of IDs per second end to end.

| Rows | Block | Connect | State | Native | First | RPC | Copy | Calls | Rate |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 10000 | 256 | 7.744 | 0.346 | 3.124 | 5.598 | 7.335 | 0.104 | 40 | 1.36 |
| 10000 | 1000 | 8.078 | 0.374 | 3.050 | 6.203 | 7.179 | 0.101 | 10 | 1.39 |
| 10000 | 4096 | 7.797 | 0.335 | 3.022 | 5.933 | 6.525 | 0.096 | 3 | 1.53 |
| 10000 | 16384 | 7.849 | 0.347 | 3.192 | 6.354 | 6.578 | 0.098 | 1 | 1.52 |
| 10000 | 65536 | 7.061 | 0.332 | 3.044 | 6.431 | 6.658 | 0.090 | 1 | 1.50 |
| 100000 | 256 | 7.324 | 0.339 | 19.155 | 5.755 | 34.367 | 1.166 | 391 | 2.91 |
| 100000 | 1000 | 7.400 | 0.336 | 20.590 | 5.448 | 27.959 | 1.045 | 100 | 3.58 |
| 100000 | 4096 | 6.990 | 0.324 | 20.083 | 5.797 | 24.986 | 1.071 | 25 | 4.00 |
| 100000 | 16384 | 6.945 | 0.318 | 20.174 | 7.618 | 24.839 | 1.027 | 7 | 4.03 |
| 100000 | 65536 | 7.021 | 0.333 | 20.516 | 19.150 | 26.691 | 0.992 | 2 | 3.75 |
| 1000000 | 256 | 7.029 | 0.329 | 181.515 | 5.702 | 300.587 | 11.123 | 3907 | 3.33 |
| 1000000 | 1000 | 7.849 | 0.339 | 183.934 | 6.041 | 228.226 | 10.081 | 1000 | 4.38 |
| 1000000 | 4096 | 7.589 | 0.332 | 180.063 | 6.287 | 201.314 | 9.883 | 245 | 4.97 |
| 1000000 | 16384 | 7.084 | 0.322 | 181.076 | 7.734 | 203.666 | 10.074 | 62 | 4.91 |
| 1000000 | 65536 | 7.512 | 0.333 | 186.519 | 18.938 | 207.224 | 10.044 | 16 | 4.83 |

For a million IDs at 4,096 per block, RPC took 201.31 ms versus 180.06 ms
locally. The smallest block required 3,907 callbacks. The largest delayed
first delivery until 18.94 ms. A starting range of 1,000–4,096 balances
these costs for further viewer work. The experiment did not tune defaults.

### Traffic and delayed receivers

Linux TCP_INFO deltas on the client's own connection count TCP payload
bytes sent and received around the full selection. They include RPC
control traffic and can include deferred acknowledgments from surrounding
calls. They exclude packet headers. They are distinct from the standalone
schema measurements below. The fixture skips these counters on other
platforms or when the required fields are unavailable.

Slow is the combined state call and 100-event request in milliseconds
while both query slots have a gated first callback. Reuse measures from
dropping one promise to completing a replacement one-ID query with the
other gate still closed. It includes another query round trip and bounds
observed slot reuse, not the time to interrupt SQL. Capacity gives the
largest retained client ID vector capacity in bytes for one complete page.

| Rows | Block | Sent B | Received B | Slow ms | Reuse ms | Capacity B |
| --- | --- | --- | --- | --- | --- | --- |
| 10000 | 256 | 3408 | 86096 | 1.682 | 0.446 | 131072 |
| 10000 | 1000 | 1032 | 81680 | 0.942 | 0.396 | 131072 |
| 10000 | 4096 | 456 | 80664 | 0.907 | 0.371 | 131072 |
| 10000 | 16384 | 312 | 80360 | 0.809 | 0.363 | 131072 |
| 10000 | 65536 | 312 | 80360 | 1.117 | 0.403 | 131072 |
| 100000 | 256 | 31848 | 858760 | 1.412 | 0.357 | 1048576 |
| 100000 | 1000 | 8304 | 815152 | 0.813 | 0.377 | 1048576 |
| 100000 | 4096 | 2256 | 804344 | 0.936 | 0.357 | 1048576 |
| 100000 | 16384 | 744 | 801272 | 1.332 | 0.414 | 1048576 |
| 100000 | 65536 | 384 | 800512 | 0.810 | 0.528 | 1048576 |
| 1000000 | 256 | 316680 | 8586216 | 1.207 | 0.379 | 8388608 |
| 1000000 | 1000 | 81168 | 8150096 | 0.910 | 0.414 | 8388608 |
| 1000000 | 4096 | 20040 | 8040792 | 1.007 | 0.477 | 8388608 |
| 1000000 | 16384 | 5208 | 8010400 | 0.987 | 0.487 | 8388608 |
| 1000000 | 65536 | 1464 | 8002752 | 0.866 | 0.408 | 8388608 |

At 100,000 rows and block 1,000 the delayed pair still allowed a state
read and 100 events in 0.813 ms. The separate state and 100-event samples
sum to 0.954 ms. The overlap and cache history preclude inferring a
speedup. An ID vector is intentionally proportional to the client page.
At 4,096 per block a server page budgets about 64 KiB for native IDs,
32 KiB for assembly and up to 256 KiB of ID payload for eight pushes,
excluding RPC metadata and other buffers. These are derived bounds.
The benchmark retains native comparison vectors and multiple test pages.
Vector capacity excludes transient reallocations. We did not profile
process peak RSS, allocator calls or CPU utilization.

### Serialization and event lookup

Standalone QueryBlock uses IDs 1 through the indicated count with no Start.
Build measures list allocation and filling. Flat measures framing into a
flat array, reading and traversing the object size. Packed measures packed
write, unpack and the same traversal. The ID codec takes one warm-up pass.
Sizes include the standalone message framing. Actual RPC uses ordinary
serialization. All times in these codec tables are microseconds.

| IDs | Build µs | Flat B | Flat µs | Packed B | Packed µs |
| --- | --- | --- | --- | --- | --- |
| 256 | 0.997 | 2080 | 0.598 | 523 | 2.89 |
| 1000 | 1.495 | 8032 | 0.697 | 2753 | 9.566 |
| 4096 | 4.582 | 32816 | 1.195 | 12034 | 53.684 |
| 16384 | 12.849 | 131120 | 3.885 | 48850 | 179.379 |
| 65536 | 120.072 | 524336 | 14.337 | 196114 | 955.597 |

For event reads, Native includes complete executor retrieval. RPC includes
decoding every present slot to a native event. The build column measures
EventsResult construction from the native batch including budget checks.
Codec and socket sizes below use the 100,000-row database. Message
builders can choose different segment boundaries from the actual RPC.
The first event build includes cold code and allocation overhead.

| Events | Native µs | RPC µs | Build µs | Flat B | Flat µs | Packed B | Packed µs | Sent B | Received B |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | 97.053 | 544.251 | 191.116 | 304 | 1.096 | 151 | 1.993 | 128 | 368 |
| 10 | 79.714 | 277.706 | 4.983 | 2640 | 2.192 | 1370 | 5.281 | 200 | 2704 |
| 50 | 211.244 | 761.274 | 8.769 | 13376 | 5.381 | 7054 | 20.128 | 520 | 13488 |
| 100 | 431.655 | 618.485 | 11.758 | 27040 | 10.562 | 14217 | 52.313 | 920 | 27064 |
| 500 | 1157.26 | 1826.36 | 93.067 | 136112 | 92.369 | 72904 | 306.602 | 4120 | 136088 |
| 1000 | 2257.52 | 3224.45 | 115.188 | 272104 | 169.294 | 147532 | 645.489 | 8120 | 272168 |

The low-valued IDs and zero-heavy example fields pack well. For 1,000
events packing reduced 272,104 bytes to 147,532 but took 645 µs versus
169 µs for flat processing. The extra codec time argues for measuring
realistic payloads before enabling packing. The timings below compare
the same batch sizes across all three fixtures in microseconds.

| Events | 10k native | 10k RPC | 100k native | 100k RPC | 1M native | 1M RPC |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | 118.335 | 621.484 | 97.053 | 544.251 | 148.204 | 679.99 |
| 10 | 90.421 | 329.086 | 79.714 | 277.706 | 85.086 | 270.266 |
| 50 | 236.371 | 951.268 | 211.244 | 761.274 | 211.72 | 879.385 |
| 100 | 518.402 | 798.937 | 431.655 | 618.485 | 500.575 | 676.213 |
| 500 | 1418.53 | 2041.31 | 1157.26 | 1826.36 | 1452.12 | 1738.39 |
| 1000 | 2281.57 | 3640.08 | 2257.52 | 3224.45 | 2037.39 | 2917.27 |

### Viewer interaction and concurrent work

For blocks of 1,000 the client requested the first 100 visible events on
entry to the first push, released the handler to continue selection,
decoded the visible batch, requested positions 501–600 and fetched a
256 KiB attachment range before awaiting page completion. The two-query
column times two simultaneous full selections on one connection. The
attachment column separately times four sequential 256 KiB calls for
one MiB. Times are milliseconds.

| Rows | Single | Two queries | First visible | Viewer total | Attachment | MiB/s |
| --- | --- | --- | --- | --- | --- | --- |
| 10000 | 7.179 | 2.920 | 2.507 | 3.873 | 5.992 | 166.9 |
| 100000 | 27.959 | 21.924 | 2.539 | 21.953 | 4.967 | 201.3 |
| 1000000 | 228.226 | 222.394 | 2.347 | 216.940 | 5.175 | 193.2 |

The 100,000-row interaction delivered visible data after 2.54 ms and
completed in 21.95 ms. The first standalone selection took 27.96 ms.
The later viewer run benefited from warm connections and caches. It
demonstrates progress under concurrent retrieval. Isolating its marginal
cost requires randomized, repeated warm and cold trials.

## Integration assessment and next steps

### Qt

Design review only. A dedicated KJ thread should own all capabilities,
promises, decoded-message lifetimes and connection teardown. A bounded
queue of owning C++ values can deliver batches to the Qt model. With
[queued Qt signals](https://doc.qt.io/qt-6/signalsandslots.html), emission
can return before the slot runs. Acknowledge only after a model or its
bounded input store accepts the data. If full, keep the handler pending
until an owning handoff succeeds. Never wait synchronously for rendering
or pass a generated reader to a widget.

On tab close invalidate its local generation, ask the KJ thread to drop
pending calls and unsubscribe, and ignore stale deliveries. Keep callback
storage independent of widget lifetime. On shutdown stop admission, resolve
or discard queued handoffs, release calls and subscriptions on KJ, close
the connection and join the KJ thread before destroying the receiving
infrastructure. Test closing a tab with an outstanding acknowledgment.

### Python

Documentation review only. The [pycapnp 2.3.0 quickstart](https://capnproto.github.io/pycapnp/quickstart.html)
describes dynamic schema loading, asynchronous two-party clients, server
implementations and capability passing via asyncio and a KJ loop context.
These are plausible building blocks for providing receiver and observer
capabilities. The [API reference](https://capnproto.github.io/pycapnp/capnp.html)
does not establish the complete N1 behavior for a Python receiver.
Check imports for C++ annotations and stream.capnp, Data with embedded
zeros, UInt64 halves, nullable unions and a callback capability sent back
over the same connection. In particular verify that a pending Python
coroutine delays finish, a rejected push prevents success and cancellation
of an asyncio task actually releases the remote question and SQL work.

If streaming dispatch or cancellation differs, keep the C++ receiver behind
a binding that publishes owning batches into Python. Another option is
a separate capability with ordinary awaited callbacks, with a likely
round-trip cost per block. Neither approach was implemented. The Python
fixture uses only the standard library and introduces no production runtime.

### Recommended N2

1. Extract a reusable native session adapter with tab lifetime, reconnect,
   database continuity checks and a bounded handoff to a headless viewer
   model. Replace fixture-only SQLite access with an explicit internal
   cancellation boundary before reuse outside tests.
2. Exercise simultaneous clients, worker fairness, shutdown under active
   SQL, observer outages, queue saturation and cancellation races. Define
   whole-connection memory limits, including decoding, segment overhead
   and concurrent responses. Revisit CPU time spent encoding on KJ.
3. Repeat measurements with randomized warm and cold trials, realistic
   message distributions, tail latencies and allocation profiling. Add
   macOS and mixed-binding conformance checks, pin diagnostic codes and
   test schema evolution before publishing an interface.

## Third-party notice

The optional targets link the official Cap’n Proto and KJ distribution.
Retain its MIT notice when redistributing copies or substantial portions,
including statically linked distributions. The authored RPC fixture
uses GPL-3.0-only. No upstream source tree is vendored.

```text
Copyright (c) 2013-2017 Sandstorm Development Group, Inc.; Cloudflare, Inc.;
and other contributors. Each commit is copyright by its respective author or
author's employer.

Licensed under the MIT License:

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## Change inventory

The [archived design](../openspec/changes/archive/2027-01-01-prototype-loopback-query-rpc/design.md)
links the new [local query RPC specification](../openspec/specs/local-query-rpc/spec.md)
through its decisions. Strict validation passed for the change and the
synchronized specifications. No ADR remains Proposed. The authored
schema belongs in the source bundles. Generated C++, imported libraries,
temporary databases, timing logs and binaries stay outside them.

| File | Change |
| --- | --- |
| `CMakeLists.txt` | Modified |
| `README.md` | Modified |
| `cmake/RpcTests.cmake` | Added |
| `docs/README.md` | Modified |
| `docs/adr/0023-local-capnp-rpc.md` | Added |
| `docs/adr/0024-client-owned-rpc-pages.md` | Added |
| `docs/adr/README.md` | Modified |
| `docs/rpc-protocol.md` | Added |
| `docs/rpc-prototype-verification.md` | Added |
| `docs/viewer-design.md` | Modified |
| `docs/viewer-navigation.md` | Modified |
| `openspec/changes/archive/2027-01-01-prototype-loopback-query-rpc/.openspec.yaml` | Added |
| `openspec/changes/archive/2027-01-01-prototype-loopback-query-rpc/design.md` | Added |
| `openspec/changes/archive/2027-01-01-prototype-loopback-query-rpc/proposal.md` | Added |
| `openspec/changes/archive/2027-01-01-prototype-loopback-query-rpc/specs/local-query-rpc/spec.md` | Added |
| `openspec/changes/archive/2027-01-01-prototype-loopback-query-rpc/tasks.md` | Added |
| `openspec/specs/local-query-rpc/spec.md` | Added |
| `scripts/check_bundles.py` | Modified |
| `scripts/pack_sources.py` | Modified |
| `scripts/rpc_fixture.py` | Added |
| `tests/rpc/client.cpp` | Added |
| `tests/rpc/convert.cpp` | Added |
| `tests/rpc/convert.hpp` | Added |
| `tests/rpc/reader.capnp` | Added |
| `tests/rpc/server.cpp` | Added |
| `tests/rpc/service.cpp` | Added |
| `tests/rpc/service.hpp` | Added |
| `tests/rpc/unit.cpp` | Added |
| `tests/rpc/worker.cpp` | Added |
| `tests/rpc/worker.hpp` | Added |
