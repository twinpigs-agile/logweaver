# V0.1 verification, 2027-01-02

[ADR 0029](../../../../docs/adr/0029-viewport-prefetch.md) extends shared
immutable retention with local demand. [Measurements](../../../../docs/viewer-prefetch.md)
give reproducible settings, memory accounting and trade-offs.

## Functional coverage

The [standalone cases](../../../../tests/viewer/viewport.cpp) use synthetic
events and manually completed tickets. They check empty and partial
views, one-row, ten-row and page moves, rapid replacement, reversal,
both sides of the pivot, distance under count and byte pressure, visible
overflow, terminal pressure, explicit retry and a 13-attempt ceiling
when every size request for seven IDs fails. They also check missing
slots, notification identities, inspection lifetime, suspension, lookup
without new demand, overlap, preemption and stale completion. Anchor
restoration exercises historical and late insertions, removal and reset.

The [integration cases](../../../../tests/rpc/viewer.cpp) use native sessions,
explicit IPv4 loopback and isolated temporary SQLite databases. They
check identities and actual server call counts. A 100-jump burst sends
only the final 10 IDs in one call. A shared flight survives the initiating
tab closing. Independent pending requests, pressure on the shared LRU,
peer reuse, retention, continuous reconnect, connection loss, restore,
replacement and query invalidation are covered. The occupied admission
slot fails a two-position request once. A four-position size refusal
tree ends after seven calls with three ready and one oversized.
The existing full ordered lookup, observer, selection, scheduling,
daemon and wire tests remain in place.

## Final regression

| Host | Configuration | CTest passed |
| --- | --- | ---: |
| Windows MinGW x64 | Debug | 551 |
| Windows MinGW x64 | Release | 551 |
| Windows MSVC x86 | Release | 551 |
| Windows MSVC x86 | Portable without daemon, SQLite or RPC | 326 |
| Linux GCC x64 | Debug | 556 |
| Linux GCC x64 | Release | 556 |
| Linux GCC x64 | Debug AddressSanitizer | 556 |
| Linux GCC x64 | Debug UndefinedBehaviorSanitizer | 556 |

All 4,203 final CTest runs passed, including grouped integration cases.
An earlier UBSan build overlapped a controller layout edit and reported
misaligned counter access. The adapter object lacked the new dispatch
code. Rebuilding all affected translation units together and rerunning
the entire suite cleared the error without suppressions.

An isolated Linux Release executable passed all 16 viewer tests with
ordinary system runtime dependencies only. Client-only builds on Windows
and Linux, the Windows daemon without RPC and Linux RPC without a daemon
also built. The optional benchmarks compiled with both Windows compilers
and Linux GCC. The performance data comes from Linux x64. No macOS,
Qt rendering or remote deployment tests were performed.

Review confirmed no persistent format, wire schema, pagination, execution,
500 ms automatic refresh or logging API changes. Index entries remain
16 bytes. The only index interface addition exposes an existing selection
token. No earlier ADR was superseded.
