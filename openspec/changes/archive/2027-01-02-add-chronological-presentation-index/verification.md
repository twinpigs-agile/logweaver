# V0 verification, 2027-01-02

The [technical report](../../../../docs/viewer-index.md) gives the Release
method, results and limitations. This change implements
[ADR 0028](../../../../docs/adr/0028-chronological-presentation-index.md).
It uses the existing ID/time pair and preserves the scope of ADRs 0020,
0022, 0026 and 0027. No change to SQL, persistent formats, the wire
schema, scheduling or the logging API.

## Functional evidence

`Chronological.*` runs in an independent GoogleTest executable.
Its reference model sorts one vector by an independently constructed
pair, checks ID/time consistency and compares rows, partition membership,
pivot, bounds, exact hits and strict neighbors. Three mt19937 seeds
(42, 20270102 and 0x5eedbeef) exercise 500 mixed steps each. Directed
cases cover both chronological directions, ties, extreme timestamps,
outward batches, late and interior entries, repeated keys, compaction,
removed pivots, empty sides, clipped anchors, reset and crossed windows.
The executable injects allocation failure on either reservation with
empty and populated indexes. Numeric checks exercise 32-bit byte
limits, PTRDIFF_MAX and SIZE_MAX without large allocations.

`Viewer.PresentOnlyCommittedRanges` in `Rpc.ConversionAndWorkers`
uses isolated synthetic events. It interleaves retrieval while a
provisional history block is outstanding, cancels, retries and checks
the final mixed order, original IDs in each range, gap, watermark and
absence of body calls. Existing N2.1 and N2.2 cases run unchanged.

## Regression matrix

| Host and compiler | Configuration | Passing CTest cases |
| --- | --- | ---: |
| Windows MinGW x64 | Debug | 542 |
| Windows MinGW x64 | Release | 542 |
| Windows MSVC x86 | Release | 542 |
| Windows MSVC x86 | Release, portable without SQLite, daemon or RPC | 317 |
| Linux GCC x64 | Debug | 547 |
| Linux GCC x64 | Release | 547 |
| Linux GCC x64 | Debug ASan | 547 |
| Linux GCC x64 | Debug UBSan | 547 |

All 4,131 CTest invocations passed. Counts include repeated configurations
and grouped RPC tests. An additional Linux Release build with daemon,
SQLite execution, RPC and examples off passed all seven standalone tests.
The isolated Linux executable links only standard runtimes and system
libraries. The portable PE executable was checked as x86. The optional
benchmark compiles on MinGW x64, MSVC x86 and GCC x64. Only the Linux
x64 run supplies timings. Client-only builds on both hosts, Windows
daemon without RPC and Linux RPC without daemon also built successfully.
No macOS run or graphical interaction measurement was made.
