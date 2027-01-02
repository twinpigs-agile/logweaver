# V0.1.1 verification

## Reproduction before correction

Added `ViewportPressure.DefaultWindowShrinksToLastSixteen` before
editing the cache. On the V0.1 implementation the isolated Release
test reached the assertion for `recovered` after the resize. Actual
false, expected true. All preceding checks passed, including 42
ordinary + 42 overflow entries before the resize, 16 pressure slots,
ten saturated updates without a request and 42 ordinary + 0 overflow
entries immediately after the resize. The failed run took 48 ms.
The same test now obtains a single 16-ID visible group starting at
85, checks every identity through 100 and needs no explicit retry.
The synthetic source exercises the existing response-size subdivision.

## Evidence by scenario

- A–E. The [standalone suite](../../../../tests/viewer/viewport.cpp)
  checks the default regression, successive visible prefixes, a body
  larger than either allowance, repeat suppression, individual oversize,
  missing data and other service failures. `PressureRecoveryUsesSharedBody`
  recovers ID 2 from the LRU with one total server call for two positions.
- F–K. Uncached and partially cached preview across the pivot preserves
  key timestamps, including the difference between an absent body and a
  real empty message. In [native tests](../../../../tests/rpc/viewer.cpp)
  100 successive positions each have an independent getState round trip.
  A controlled clock advances by 200 ms per position. Before release
  the server counts zero event calls and zero positions. After release
  it counts three calls and 30 positions, including 20 neighbors.
  A fully cached second release adds no positions. The older same-turn
  rapid jump test remains intact.
- L–N, R–T. Movements at 50 ms intervals end at 450 ms. A real
  incremental query starts at 500 ms on the independent refresh clock.
  Reconciliation at 540 ms keeps the 550 ms deadline. The controller
  refuses to settle at 549 ms, then loads 20 positions in three calls
  at 550 ms. Synthetic tests cover a 33 ms configuration, inserted
  rows around an anchor, viewport resizing and empty demand.
- O–Q. Two obsolete synthetic tickets finish during preview without new
  work. The loopback test holds a real response behind a promise,
  detaches one consumer and releases the other. A state round trip
  progresses while held. The shared call covers five IDs once. A
  partially cached explicit jump then adds exactly two IDs.
- U–Z. Suspension, continuous reconnect, restore, selection replacement
  and close retire pending activation. Search, bookmark and ordinary
  movement start immediately. Explicit early completion bypasses the
  delay. No preview timer exists on held input and no deadline remains
  after successful activation.

The [latency report](../../../../docs/viewer-navigation-latency.md) records
server-observed demand for 52 configurations, three trials each, in
a separate Release run. Timing is descriptive. Tests have no latency
thresholds. All communication is between the project's own components
on 127.0.0.1 with isolated synthetic data.

## Final regression

| Host | Configuration | Passing CTest invocations |
| --- | --- | ---: |
| Windows MinGW x64 | Debug | 557 |
| Windows MinGW x64 | Release | 557 |
| Windows MSVC x86 | Release | 557 |
| Windows MSVC x86 | Portable without daemon, SQLite or RPC | 332 |
| Linux GCC x64 | Debug | 562 |
| Linux GCC x64 | Release | 562 |
| Linux GCC x64 | ASan | 562 |
| Linux GCC x64 | UBSan | 562 |

All 4,251 passed. Counts include grouped RPC tests and repeated
configurations. Before starting the full builds the changed layout
headers were finalized and explicitly refreshed. Build logs confirmed
recompilation of the cache, controller, adapter, server and affected
tests in all applicable configurations. There were no sanitizer
suppressions. The additional independent Linux build passed 22 tests
without daemon, RPC or SQLite. Client-only builds on both hosts,
the Windows daemon without RPC and Linux RPC without a daemon built.
The navigation experiment compiled on Windows x86 and x64 and ran on
Linux x64. No GUI, macOS or real remote network measurements were made.

[ADR 0030](../../../../docs/adr/0030-viewport-preview.md) is Proposed
pending author acceptance. It extends the existing ownership decision,
which remains Accepted. Painting, selection coordinates, storage
and wire formats remain unchanged.
