# W4.3 SQLite layout, performance and verification

## Conclusions

Adopt **E** with a named unique source index. Schema v5 clusters payloads by
explicit ingestion ID and covers ordered time and severity filters. On
100,000 mixed rows, first delivery of 1,000 IDs fell from **6.39 to 0.235 ms**,
full broad selection from **792 to 21 ms**, and 100 scattered events from
**1.29 to 0.42 ms**. The file fell from **171.57 to 64.38 MiB**.
Throughput grew from **45,128 to 76,664 inserts/s**. These are local samples.

The advantage depends strongly on row width. At one million short messages
the broad selection gain was 3.7×. Replaying a 1,000-row batch and expiring
the entire short-message data set in two passes were slower. D writes faster
and occupies less space. E earns its extra index through repeated interactive
time and severity reads. Backward paging also needed a separate SQL fix.

[ADR 0021](adr/0021-sqlite-event-layout.md) records the layout.
[ADR 0022](adr/0022-persistent-database-identity.md) binds a query to one
database. The [W4.2 report](weaveql-identifier-verification.md) remains
historical evidence.

## What changed

The source key remains `(storage_id, counter)`. The table is STRICT.
The last column now aliases the rowid. Remove the composite PRIMARY KEY,
WITHOUT ROWID on events and the old unique events_ingestion_id index.
Retain every other event column, including signed nullable source offset.
The checkpoint table stays STRICT WITHOUT ROWID. The essential v5 DDL is

```sql
-- Last column of events
ingestion_id INTEGER PRIMARY KEY NOT NULL CHECK (ingestion_id >= 1)

-- Required event indexes
CREATE UNIQUE INDEX events_identity ON events(storage_id, counter);
CREATE INDEX events_utc_ns ON events(utc_ns);
CREATE INDEX events_cover ON events(ingestion_id, utc_ns, severity);

CREATE TABLE database_state (
    id INTEGER PRIMARY KEY CHECK (id = 1),
    last_ingestion_id INTEGER NOT NULL CHECK (last_ingestion_id >= 0),
    database_id BLOB NOT NULL CHECK (length(database_id) = 16)
) STRICT;
PRAGMA user_version=5;
```

The [schema implementation](../src/daemon/sqliteschema.cpp) checks declared
definitions, required ordinary keys in order, effective BINARY collation,
uniqueness, partial flags, singleton state and key range. Direction and
auxiliary rowids do not change compatibility. State starts at zero with
one platform UUID generated inside creation, encoded high then low in
network byte order. Check version 4 and RFC variant bits on read. Under
[ADR 0010](adr/0010-pre-release-persistent-format-compatibility-policy.md)
only an empty unversioned database can be initialized. Keep old files with
matching binaries. No v4 conversion. Local ring format v8 and client ABI stay fixed.

The daemon supplies every positive signed 64-bit ID explicitly from the
writer-owned watermark, including after complete deletion. A direct SQL
writer omitting the key could invoke SQLite rowid generation and violate
this contract. Use the collector. No AUTOINCREMENT, reuse of committed
numbers, timestamp sorting for assignment or MAX-based recovery.
Duplicate and collision resolution, INT64_MAX handling, rollback and
atomic checkpoint publication are unchanged. Cleanup now selects integer
keys from the UTC index and deletes by primary key after finishing selection.

Both [daemon](../src/daemon/database.hpp) and [reader](../src/query/executor.hpp)
expose one `DatabaseState{database_id,last_ingestion_id}`. Validation reads
the UUID with the watermark and checks surviving keys. An initial query
captures both values in its query snapshot. Every reusable origin carries
that UUID with H, NOW, the fixed offset and immutable parameters. Reuse
checks the connection's validated identity before interpreting positions.
Only a new incremental interval needs a fresh upper bound. Every call
releases the read transaction. Complete ordered get_events and bounded
attachment slices keep their existing contracts.

## Reproduction

Measurements on 2027-01-01 used x86-64 Ubuntu 24.04 in WSL2, Linux
6.18.58.1-microsoft-standard-WSL2, Ryzen 7 3700X, 16 logical CPUs and
15 GiB guest RAM. GCC 13.3.0, C++20 Release `-O3 -DNDEBUG`, Ninja, Linux
ext4 under /tmp. No sanitizer timings. The measurement executable linked
the distribution SQLite 3.45.1 shared library for dbstat using compatible
public declarations from the local SQLite 3.53.4 development package.
The CMake project tests use their own configured SQLite. Relevant 3.45.1
options include ENABLE_DBSTAT_VTAB, THREADSAFE=1, DIRECT_OVERFLOW_READ,
SECURE_DELETE, TEMP_STORE=1, DEFAULT_MMAP_SIZE=0, MAX_VARIABLE_NUMBER=250000,
and no STAT4. Each run prints the full option list.

Use the [driver](../scripts/benchmark_sqlite.sh) with the
[C++ benchmark](../tests/benchmarks/sqlite.cpp) from this revision for
both source trees. Install GCC, CMake, Ninja, GTest, the SQLite runtime and
a SQLite3 CMake CONFIG package defining SQLite::SQLite3. Set SQLITE_INCLUDE
to its header directory. Here that directory also contains SQLite3Config.cmake.
The build directory must be two levels below the respective source root.
From the repository root run

```bash
set -eo pipefail
root=$PWD
old=$(mktemp -d /tmp/logweaver-w42.XXXXXXXX)
git archive 5fe53204c7e26340c9dc9b3c0d3919a2bdc65ddb | tar -x -C "$old"
export SQLITE_INCLUDE="$root/build/phase3d-sqlite"
for tree in "$old" "$root"; do
  cmake -S "$tree" -B "$tree/build/release" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DSQLite3_DIR="$SQLITE_INCLUDE" -DLOGWEAVER_BUILD_DAEMON=ON \
    -DLOGWEAVER_BUILD_SQLITE_QUERY=ON -DBUILD_TESTING=ON
  cmake --build "$tree/build/release" -j 3 --target logweaver_query_sqlite \
    CMakeFiles/logweaver_daemon_tests.dir/src/daemon/database.cpp.o \
    CMakeFiles/logweaver_daemon_tests.dir/src/daemon/sqlitedatabase.cpp.o
done
BUILD="$old/build/release" LAYOUTS="D E C B F1 F2 G H A" \
  DATASETS="100000:mixed:500 10000:blob:50" bash scripts/benchmark_sqlite.sh > build/candidates.txt
BUILD="$old/build/release" LAYOUTS="A D E" DATASETS=1000000:small:1000 \
  bash scripts/benchmark_sqlite.sh > build/scale.txt
BUILD="$root/build/release" bash scripts/benchmark_sqlite.sh > build/native.txt
```

The driver creates a private directory and a fresh database per run and
removes its temporary data. Keep the extracted build tree for repeat runs
or discard it afterwards. Override SQLITE with a library path to change
the link target. No user databases, network, persistent benchmark files
or durability shortcuts. The existing root build was named iid-release.
The original W4.2 baseline was taken before production edits. The comparison
matrix repeats A using unchanged W4.2 objects. For alternatives only,
open the normal writer and reader on a fresh valid empty v4 file, change
its empty event layout and let SQLite reprepare statements. This isolates
layout costs without weakening production validation. Candidate rowid
tables use inline UNIQUE (autoindex). Final native runs use named indexes,
the real v5 schema and UUID, new cleanup and backward SQL. The main timing
series predates consolidation of the two open-time state validation reads.
Opening is outside all timed sections.

### Method and data

- WAL, synchronous FULL, 4096-byte pages, cache_size −2000 (about 2 MiB per connection),
  automatic checkpoint threshold 1000 pages. Checkpoint and truncate the
  WAL after inserts and before measuring the main file. No OS cache flush.
- MT19937 seed 43, UTC day 2026-12-01, fixed NOW at the next midnight and
  zero query offset. Groups of four share nominal evenly spaced timestamps.
  Mixed and attachment sets delay about one fifth of events by up to six hours.
  Eight storage UUIDs rotate by snapshot with independent counters, hosts
  server01 through server08, source offsets −180 to +240 minutes, six apps,
  16 PIDs starting at 1234, 128 thread values, two repeated tags. About 1%
  of messages mention Timeout. Selection inputs are reproducible. Runtime
  UUIDs and reception clocks vary and are outside the filters.
- 10k **blob**, 50 events per transaction, mixed text and every hundredth
  event carrying 64 KiB (100 attachments). 100k **mixed**, 500 per transaction,
  about equal shares of 48, 256 and 1024 bytes, no attachments. Both use
  3% trace, 12% debug, 74% info, 10% warning, 0.82% error, 0.10% critical,
  0.04% fatal and 0.04% system in expectation.
- 1M **small**, one source, 48-byte messages, no attachments, roughly
  uniform across all eight levels, snapshots of 1000. A, D, E and v5 at
  this scale. The full candidate and query grid uses the smaller sets.
- Timed wall-clock intervals use steady_clock. Production reader calls
  include SQL generation, binding, preparation, lookahead, copying and
  transaction release. Parse and semantic analysis precede timing.
  PROFILE counters include transaction statements. Peak ID storage is
  vector capacity × 8, excluding allocator, caller accumulation and SQLite.
  First means first returned chunk, not the first SQLite step.
- Main comparisons are one run per layout and distribution, followed by
  three warm broad passes (one at 1M). The scale and layout sweeps overlapped
  in the guest. Shared CPU and filesystem activity, checkpoint phase, caches,
  other builds and small samples limit precision. Interpret small differences
  cautiously. No simultaneous viewer and writer contention benchmark.

## Layout comparison

A uses the composite source key WITHOUT ROWID, unique ingestion index and
UTC index. B adds (ingestion_id, utc_ns). C adds (ingestion_id, utc_ns,
severity) to A instead. D uses the integer primary key, unique source key
and UTC index. E adds C's covering key to D. F1 and F2 replace D's UTC
key with (utc_ns, ingestion_id) and (utc_ns, severity, ingestion_id).
G adds (severity, ingestion_id, utc_ns) to D. H adds (hostname, pid,
ingestion_id) to D. All additional candidate indexes are non-unique. The ingestion key
enforces uniqueness independently.

100k mixed, milliseconds except rates and space. Q1 through Q8 refer to
the workload below. Fetch is 100 shuffled sparse IDs. Delete combines
two retention intervals. Fresh selection precedes ANALYZE.

| Layout | Q1 | Q2 | Q3 | Q4 | Q5 | Q7 | Q8 | Fetch | Insert/s | Delete ms | MiB |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A | 792.311 | 717.098 | 2.980 | 721.558 | 710.364 | 710.723 | 702.742 | 1.291 | 45,128 | 1649.635 | 171.57 |
| B | 19.785 | 7.987 | 7.159 | 789.404 | 759.566 | 713.004 | 731.555 | 1.321 | 43,846 | 1759.904 | 175.57 |
| C | 20.010 | 8.729 | 2.952 | 12.429 | 13.767 | 771.011 | 750.448 | 1.378 | 43,049 | 1757.829 | 175.75 |
| D | 32.747 | 20.044 | 0.166 | 24.593 | 26.599 | 26.574 | 25.051 | 0.447 | 83,198 | 943.117 | 61.95 |
| E | 21.483 | 7.468 | 0.178 | 11.412 | 13.069 | 28.204 | 25.158 | 0.418 | 77,507 | 1054.433 | 64.38 |
| F1 | 35.906 | 22.096 | 0.220 | 27.207 | 29.167 | 29.326 | 26.724 | 0.411 | 72,913 | 951.496 | 62.34 |
| F2 | 32.953 | 20.398 | 0.201 | 24.487 | 25.919 | 27.683 | 25.234 | 0.431 | 81,745 | 915.595 | 62.52 |
| G | 33.372 | 20.271 | 0.211 | 24.847 | 2.537 | 26.767 | 25.193 | 0.415 | 81,640 | 1022.089 | 64.39 |
| H | 34.136 | 20.651 | 0.176 | 25.196 | 27.194 | 97.069 | 1.383 | 0.445 | 71,567 | 1086.531 | 64.55 |
| v5 | 21.131 | 7.530 | 0.212 | 11.213 | 12.716 | 27.954 | 27.261 | 0.420 | 76,664 | 1073.230 | 64.38 |

B left severity checks expensive. C helped them but left host filters,
point reads and scattered composite inserts costly. D removes the second
lookup and is a strong space and ingestion choice. E's cover cost 2.43 MiB
and about 7% of D's insertion rate on mixed data. It approximately halved
recent and error query times or better. F1 duplicates an implicit rowid.
F2 adds width without eliminating the delivery sort. G wins exact severity,
H wins the paired host and PID predicate but can slow host-only delivery.
Do not maintain all these overlapping trees.

### Storage and scale

dbstat sizes in MiB including overflow. Source identity is intrinsic to
A–C's event tree. D onward use the event tree for ingestion and a separate
source key. Extra is the covering or specialized candidate index. File
includes schema, state, checkpoints and any free pages. Heights and
percent page use are for the main tree excluding overflow, root level one.

| Layout | Rows | Events | Source | Ingestion | UTC | Extra | File | B/event | Levels | Used % |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A | 100000 | 164.98 | 0.00 | 3.02 | 3.55 | 0.00 | 171.57 | 1799.0 | 5 | 91.4 |
| B | 100000 | 164.98 | 0.00 | 3.02 | 3.55 | 4.00 | 175.57 | 1841.0 | 5 | 91.4 |
| C | 100000 | 164.98 | 0.00 | 3.02 | 3.55 | 4.19 | 175.75 | 1842.9 | 5 | 91.4 |
| D | 100000 | 57.23 | 2.92 | 0.00 | 1.79 | 0.00 | 61.95 | 649.6 | 3 | 90.1 |
| E | 100000 | 57.23 | 2.92 | 0.00 | 1.79 | 2.43 | 64.38 | 675.0 | 3 | 90.1 |
| F1 | 100000 | 57.23 | 2.92 | 0.00 | 2.17 | 0.00 | 62.34 | 653.6 | 3 | 90.1 |
| F2 | 100000 | 57.23 | 2.92 | 0.00 | 2.36 | 0.00 | 62.52 | 655.6 | 3 | 90.1 |
| G | 100000 | 57.23 | 2.92 | 0.00 | 1.79 | 2.44 | 64.39 | 675.1 | 3 | 90.1 |
| H | 100000 | 57.23 | 2.92 | 0.00 | 1.79 | 2.61 | 64.55 | 676.9 | 3 | 90.1 |
| v5 | 100000 | 57.23 | 2.92 | 0.00 | 1.79 | 2.43 | 64.38 | 675.0 | 3 | 90.1 |
| A | 10000 | 22.70 | 0.00 | 0.29 | 0.36 | 0.00 | 23.36 | 2449.4 | 4 | 90.1 |
| B | 10000 | 22.70 | 0.00 | 0.29 | 0.36 | 0.39 | 23.75 | 2490.8 | 4 | 90.1 |
| C | 10000 | 22.70 | 0.00 | 0.29 | 0.36 | 0.42 | 23.78 | 2493.2 | 4 | 90.1 |
| D | 10000 | 11.98 | 0.29 | 0.00 | 0.17 | 0.00 | 12.46 | 1306.2 | 3 | 89.7 |
| E | 10000 | 11.98 | 0.29 | 0.00 | 0.17 | 0.23 | 12.69 | 1330.4 | 3 | 89.7 |
| F1 | 10000 | 11.98 | 0.29 | 0.00 | 0.20 | 0.00 | 12.49 | 1309.5 | 3 | 89.7 |
| F2 | 10000 | 11.98 | 0.29 | 0.00 | 0.22 | 0.00 | 12.51 | 1311.5 | 3 | 89.7 |
| G | 10000 | 11.98 | 0.29 | 0.00 | 0.17 | 0.23 | 12.69 | 1330.8 | 3 | 89.7 |
| H | 10000 | 11.98 | 0.29 | 0.00 | 0.17 | 0.23 | 12.69 | 1330.8 | 3 | 89.7 |
| v5 | 10000 | 11.98 | 0.29 | 0.00 | 0.17 | 0.23 | 12.69 | 1330.4 | 3 | 89.7 |
| A | 1000000 | 154.64 | 0.00 | 31.72 | 37.21 | 0.00 | 223.58 | 234.4 | 5 | 89.1 |
| D | 1000000 | 139.87 | 31.72 | 0.00 | 18.59 | 0.00 | 190.19 | 199.4 | 3 | 98.6 |
| E | 1000000 | 139.87 | 31.72 | 0.00 | 18.59 | 24.75 | 214.94 | 225.4 | 3 | 98.6 |
| v5 | 1000000 | 139.87 | 31.72 | 0.00 | 18.59 | 24.75 | 214.94 | 225.4 | 3 | 98.6 |

Index depth / utilization on the mixed set, ordered by tree name. The
auxiliary composite keys in A–C cost space even on indexes containing
only one explicit integer. Much of the mixed file difference is in the
main tree itself, including overflow for wide index records.

- A — `events_ingestion_id` 3 / 87.5%, `events_utc_ns` 3 / 89.0%

- B — `events_cover` 3 / 87.6%, `events_ingestion_id` 3 / 87.5%, `events_utc_ns` 3 / 89.0%

- C — `events_cover` 3 / 88.0%, `events_ingestion_id` 3 / 87.5%, `events_utc_ns` 3 / 89.0%

- D — `events_utc_ns` 3 / 89.4%, `sqlite_autoindex_events_1` 3 / 90.7%

- E — `events_cover` 3 / 87.5%, `events_utc_ns` 3 / 89.4%, `sqlite_autoindex_events_1` 3 / 90.7%

- F1 — `events_utc_ns` 3 / 89.6%, `sqlite_autoindex_events_1` 3 / 90.7%

- F2 — `events_utc_ns` 3 / 90.0%, `sqlite_autoindex_events_1` 3 / 90.7%

- G — `events_severity` 3 / 87.1%, `events_utc_ns` 3 / 89.4%, `sqlite_autoindex_events_1` 3 / 90.7%

- H — `events_host` 3 / 85.7%, `events_utc_ns` 3 / 89.4%, `sqlite_autoindex_events_1` 3 / 90.7%

- v5 — `events_cover` 3 / 87.5%, `events_identity` 3 / 90.7%, `events_utc_ns` 3 / 89.4%

### Ingestion and cleanup

Time only the production store call with validated synthetic snapshots,
including row inserts, CRC conflict handling, watermark and checkpoint
transactions. Percentiles are sorted samples at floor((n−1)p). WAL is the
maximum observed file length after commits, not cumulative traffic.
Retry and conflict columns are mean milliseconds for ten replays of the
last batch unchanged or with changed messages, asserting the collision
count. The generator, ring writes and copying are excluded.

Retention replays the production statements under deferred transactions
in batches of 5000 with deterministic cutoffs at noon and the next
midnight. Candidate layouts still select and delete by source pair.
Native v5 uses the covered integer key. Partial expiration removed
52,588 mixed, 5,228 blob and 500,000 small events. The mixed sets leave
gaps from late arrivals. Re-select sparse history before expiring the
rest and assert zero survivors. No automatic VACUUM.

| Layout | Rows | Insert/s | Mean ms | p50 | p95 | p99 | WAL MiB | Retry | Conflict | Partial ms | Rest ms | Sparse ms |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A | 100000 | 45,128 | 11.080 | 7.693 | 23.828 | 26.662 | 5.23 | 4.244 | 4.154 | 968.347 | 681.288 | 289.442 |
| B | 100000 | 43,846 | 11.403 | 8.071 | 22.205 | 26.975 | 5.28 | 2.996 | 3.055 | 1000.760 | 759.144 | 8.813 |
| C | 100000 | 43,049 | 11.615 | 8.507 | 22.740 | 25.025 | 5.32 | 4.239 | 4.130 | 999.518 | 758.311 | 8.948 |
| D | 100000 | 83,198 | 6.010 | 4.189 | 15.686 | 18.280 | 4.46 | 0.541 | 0.518 | 534.131 | 408.986 | 15.931 |
| E | 100000 | 77,507 | 6.451 | 4.465 | 15.582 | 19.631 | 4.60 | 0.523 | 0.514 | 592.149 | 462.284 | 9.373 |
| F1 | 100000 | 72,913 | 6.857 | 4.325 | 18.860 | 24.533 | 4.61 | 0.525 | 0.540 | 536.527 | 414.969 | 15.956 |
| F2 | 100000 | 81,745 | 6.117 | 4.118 | 16.628 | 17.732 | 4.61 | 0.520 | 0.512 | 515.916 | 399.679 | 15.431 |
| G | 100000 | 81,640 | 6.124 | 4.342 | 14.764 | 16.268 | 4.56 | 0.529 | 0.505 | 588.356 | 433.733 | 15.682 |
| H | 100000 | 71,567 | 6.986 | 4.719 | 17.122 | 19.226 | 4.67 | 0.509 | 0.510 | 621.452 | 465.079 | 15.616 |
| v5 | 100000 | 76,664 | 6.522 | 4.581 | 15.880 | 17.374 | 4.60 | 0.508 | 0.509 | 607.363 | 465.867 | 9.326 |
| A | 10000 | 14,703 | 3.401 | 2.477 | 11.231 | 14.796 | 4.17 | 0.246 | 0.224 | 91.320 | 64.389 | 31.927 |
| B | 10000 | 14,457 | 3.459 | 2.428 | 12.343 | 16.383 | 4.18 | 0.228 | 0.228 | 110.067 | 61.523 | 1.020 |
| C | 10000 | 14,194 | 3.523 | 2.452 | 11.802 | 15.618 | 4.14 | 0.238 | 0.232 | 103.556 | 60.066 | 1.074 |
| D | 10000 | 15,857 | 3.153 | 2.194 | 6.073 | 14.164 | 4.09 | 0.059 | 0.055 | 55.835 | 36.199 | 1.897 |
| E | 10000 | 17,034 | 2.935 | 2.093 | 6.053 | 12.931 | 4.02 | 0.059 | 0.055 | 70.029 | 37.449 | 1.047 |
| F1 | 10000 | 18,281 | 2.735 | 2.079 | 4.232 | 10.640 | 4.05 | 0.059 | 0.055 | 60.611 | 36.576 | 2.005 |
| F2 | 10000 | 17,336 | 2.884 | 2.062 | 4.807 | 11.329 | 4.08 | 0.055 | 0.056 | 56.803 | 36.371 | 1.934 |
| G | 10000 | 18,353 | 2.724 | 2.109 | 4.290 | 11.340 | 4.08 | 0.072 | 0.054 | 60.778 | 40.798 | 1.879 |
| H | 10000 | 17,860 | 2.800 | 2.153 | 4.293 | 11.553 | 4.11 | 0.056 | 0.056 | 60.222 | 38.460 | 1.903 |
| v5 | 10000 | 17,396 | 2.874 | 2.132 | 4.942 | 13.220 | 4.11 | 0.052 | 0.055 | 68.208 | 42.704 | 1.083 |
| A | 1000000 | 148,819 | 6.720 | 5.533 | 17.841 | 19.925 | 4.15 | 0.858 | 0.859 | 1665.120 | 1577.770 | 345.422 |
| D | 1000000 | 171,825 | 5.820 | 4.779 | 16.544 | 19.154 | 4.13 | 1.142 | 1.708 | 1566.070 | 1589.660 | 109.853 |
| E | 1000000 | 159,915 | 6.253 | 5.116 | 16.788 | 18.598 | 4.21 | 1.101 | 1.109 | 1772.030 | 1715.690 | 101.678 |
| v5 | 1000000 | 162,983 | 6.136 | 5.186 | 15.639 | 17.950 | 4.21 | 1.158 | 1.122 | 1752.810 | 1705.510 | 98.392 |

At 1M simple events A's duplicate pass took 0.858 ms against 1.158 ms
in v5. Composite-key probes can reach CRCs directly in A. Two-phase
expiration rose from 3.24 s to 3.46 s. The additional tree still needs
deletion work. In mixed data the same comparison favored v5, 1.07 s
against 1.65 s.

## Selection workload and plans

Q1–Q13 use the [executable expressions](../tests/benchmarks/sqlite.cpp).
Q1 is `time >= @1970-01-01T00:00Z`. Q2 uses `time >= $NOW - 1h`.
Q3 includes 10:00 and excludes 10:05 UTC on December 1. Q4–9 add
filters to a 24-hour lower bound. Q10 and Q11 compare the 09:00–18:00
window over seven days in source and query time respectively. Q12 and
Q13 use the following shared 24-hour scope.

```weaveql
LET $errors = { severity >= @error };
time >= $NOW - 24h AND (hostname, pid) IN $errors.(hostname, pid)
```

```weaveql
LET $errors = { severity >= @error ORDER BY time DESC LIMIT 100 };
time >= $NOW - 24h AND pid IN $errors.pid
```

Fresh counts were equal for every compared layout and unchanged by
ANALYZE. The last three filter probes (raw SQL labels Q14–Q16) add roughly 50%, 0.1% and 0% selectivity.
The separate increment and navigation runs below are task Q14 and Q15.
IDs per chunk 1000 except 50,000 for the two list subqueries to bound
repeated inner work. Logical pages hold 50,000. Elapsed times in ms.
Counters cover the complete 100k v5 run for each expression.

| Filter | 10k hits | 100k hits | A total | v5 first | v5 total | Analyzed v5 | Statements | VM steps | Sorts |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Q1 all | 10000 | 100000 | 792.311 | 0.235 | 21.131 | 19.339 | 301 | 902900 | 0 |
| Q2 recent | 347 | 3407 | 717.098 | 6.912 | 7.530 | 7.411 | 13 | 727502 | 0 |
| Q3 narrow | 33 | 348 | 2.980 | 0.212 | 0.212 | 0.159 | 4 | 5604 | 1 |
| Q4 ≥ error | 110 | 924 | 721.558 | 11.213 | 11.213 | 10.931 | 4 | 1385456 | 0 |
| Q5 warning | 988 | 9666 | 710.364 | 1.453 | 12.716 | 13.062 | 31 | 1413564 | 0 |
| Q6 error, critical, fatal | 106 | 889 | 709.094 | 14.390 | 14.391 | 14.730 | 4 | 1775458 | 0 |
| Q7 server01 | 1209 | 12144 | 710.723 | 2.235 | 27.954 | 28.327 | 40 | 1519870 | 0 |
| Q8 server01 + PID 1234 | 83 | 790 | 702.742 | 27.261 | 27.261 | 26.523 | 4 | 1509341 | 0 |
| Q9 Timeout NOCASE | 102 | 937 | 794.134 | 93.585 | 93.585 | 90.133 | 4 | 1778049 | 0 |
| Q10 source | 3727 | 37259 | 756.102 | 8.979 | 41.692 | 40.775 | 115 | 2551911 | 0 |
| Q11 query | 3743 | 37523 | 722.025 | 5.635 | 22.359 | 22.865 | 115 | 1802801 | 0 |
| Q12 pairs | 6082 | 97518 | 2196.530 | 51.392 | 100.367 | 99.467 | 7 | 4359753 | 0 |
| Q13 last 100 | 9733 | 97518 | 858.689 | 25.321 | 49.527 | 49.183 | 7 | 2304717 | 200 |
| 12 hours | 4772 | 47412 | 703.805 | 3.720 | 14.814 | 14.520 | 145 | 1082335 | 0 |
| critical | 16 | 104 | 694.177 | 11.119 | 11.119 | 10.818 | 4 | 1382996 | 0 |
| future | 0 | 0 | 690.391 | 6.494 | 6.494 | 6.766 | 4 | 400029 | 0 |

The small PID universe makes both nested memberships broad. They are
stress cases for repeated list construction, not sparse navigation.
At 1M the first six predicates returned 1000000, 41664, 3472, 499871, 125234, 374910 IDs respectively.

### EXPLAIN QUERY PLAN

Production SQL, first ascending Q1 chunk, and unmodified leading plan
details from the mixed runs. The benchmark emits all statements and
plans. These strings describe this SQLite build only.

```text
SELECT m.ingestion_id FROM events AS m WHERE m.ingestion_id <= ?1 AND m.utc_ns >= ?2 AND ((m.utc_ns >= ?2)) ORDER BY m.ingestion_id ASC LIMIT ?3
```

| Layout | Q1 | Q3 | Q3 sorts |
| --- | --- | --- | --- |
| A | `SEARCH m USING INDEX events_ingestion_id (ingestion_id<?)` | `SEARCH m USING INDEX events_utc_ns (utc_ns>? AND utc_ns<?)` | 1 |
| B | `SEARCH m USING COVERING INDEX events_cover (ingestion_id<?)` | `SEARCH m USING COVERING INDEX events_cover (ingestion_id<?)` | 0 |
| C | `SEARCH m USING COVERING INDEX events_cover (ingestion_id<?)` | `SEARCH m USING INDEX events_utc_ns (utc_ns>? AND utc_ns<?)` | 1 |
| D | `SEARCH m USING INTEGER PRIMARY KEY (rowid<?)` | `SEARCH m USING COVERING INDEX events_utc_ns (utc_ns>? AND utc_ns<?)` | 1 |
| E | `SEARCH m USING COVERING INDEX events_cover (ingestion_id<?)` | `SEARCH m USING COVERING INDEX events_utc_ns (utc_ns>? AND utc_ns<?)` | 1 |
| F1 | `SEARCH m USING INTEGER PRIMARY KEY (rowid<?)` | `SEARCH m USING COVERING INDEX events_utc_ns (utc_ns>? AND utc_ns<?)` | 1 |
| F2 | `SEARCH m USING INTEGER PRIMARY KEY (rowid<?)` | `SEARCH m USING COVERING INDEX events_utc_ns (utc_ns>? AND utc_ns<?)` | 1 |
| G | `SEARCH m USING INTEGER PRIMARY KEY (rowid<?)` | `SEARCH m USING COVERING INDEX events_utc_ns (utc_ns>? AND utc_ns<?)` | 1 |
| H | `SEARCH m USING INTEGER PRIMARY KEY (rowid<?)` | `SEARCH m USING COVERING INDEX events_utc_ns (utc_ns>? AND utc_ns<?)` | 1 |
| v5 | `SEARCH m USING COVERING INDEX events_cover (ingestion_id<?)` | `SEARCH m USING COVERING INDEX events_utc_ns (utc_ns>? AND utc_ns<?)` | 1 |

```text
A lookup  CO-ROUTINE requested
A lookup  SCAN 50 CONSTANT ROWS
A lookup  SCAN r
A lookup  SEARCH m USING INDEX events_ingestion_id (ingestion_id=?) LEFT-JOIN
v5 lookup  CO-ROUTINE requested
v5 lookup  SCAN 50 CONSTANT ROWS
v5 lookup  SCAN r
v5 lookup  SEARCH m USING INTEGER PRIMARY KEY (rowid=?) LEFT-JOIN
v5 cleanup  SEARCH events USING COVERING INDEX events_utc_ns (utc_ns<?)
v5 Q3  SEARCH m USING COVERING INDEX events_utc_ns (utc_ns>? AND utc_ns<?)
v5 Q3  USE TEMP B-TREE FOR ORDER BY
v5 Q4  SEARCH m USING COVERING INDEX events_cover (ingestion_id<?)
v5 Q4  SCALAR SUBQUERY 2
v5 Q4  MATERIALIZE q1
v5 Q4  SCAN CONSTANT ROW
v5 Q4  SCAN q1
v5 Q4  SCALAR SUBQUERY 3
v5 Q4  SCAN q1
G Q5  SEARCH m USING COVERING INDEX events_severity (severity=? AND ingestion_id<?)
H Q8  SEARCH m USING INDEX events_host (hostname=? AND pid=? AND ingestion_id<?)
v5 Q12  SEARCH m USING INTEGER PRIMARY KEY (rowid<?)
v5 Q12  SCALAR SUBQUERY 4
v5 Q12  MATERIALIZE q1
v5 Q12  SCAN CONSTANT ROW
v5 Q12  SCAN q1
v5 Q12  SCALAR SUBQUERY 5
v5 Q12  SCAN q1
v5 Q12  LIST SUBQUERY 6
v5 Q12  SEARCH q4 USING INTEGER PRIMARY KEY (rowid<?)
v5 Q12  SCALAR SUBQUERY 2
v5 Q12  SCAN q1
v5 Q13  SEARCH m USING INTEGER PRIMARY KEY (rowid<?)
v5 Q13  SCALAR SUBQUERY 4
v5 Q13  MATERIALIZE q1
v5 Q13  SCAN CONSTANT ROW
v5 Q13  SCAN q1
v5 Q13  SCALAR SUBQUERY 5
v5 Q13  SCAN q1
v5 Q13  LIST SUBQUERY 6
v5 Q13  SEARCH q4 USING INDEX events_utc_ns (utc_ns>?)
v5 Q13  SCALAR SUBQUERY 2
v5 Q13  SCAN q1
v5 Q13  USE TEMP B-TREE FOR RIGHT PART OF ORDER BY
```

A range SEARCH can still traverse almost every row. A's secondary
ingestion tree must visit the wide table for time. The UTC range on D–H
already supplies rowid for Q3. Sorting a few hundred matches is cheap
relative to searching the full insertion interval. Q7–10 need payload
fields or source offset. Q12 scans a materialized scalar and builds a
membership list per statement. Q13 also sorts time ties. Constant request
rows in get_events are scanned, with one indexed join per distinct ID.

On the mixed run ANALYZE changed B Q3 to the UTC index plus sort, G Q6
to the rowid range and H Q7 and Q12 to rowid ranges. No v5 plan changed
among the sixteen predicates. PRAGMA optimize after ANALYZE produced
no further changes in this grid. No new maintenance requirement or
selection INDEXED BY. The existing retention hint is unchanged.

### Pagination, scale and increments

Warm post-statistics broad runs. Page and chunk are independent. The
first page time starts at the initial call and includes all its chunks.
Count every BEGIN, state read, selection and COMMIT. Each next request
uses the previous chunk's continuation after its transaction closes.

| v5 direction/page | Chunk | Hits | First ms | Page ms | Total ms | IDs/s | SQL | VM | Sorts | Peak B |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| asc500 | 100 | 100000 | 0.053 | 0.212 | 32.566 | 3,070,660 | 3001 | 929000 | 0 | 1024 |
| desc500 | 100 | 100000 | 0.059 | 0.186 | 30.159 | 3,315,720 | 3001 | 831997 | 0 | 1024 |
| asc50000 | 100 | 100000 | 0.151 | 16.308 | 32.227 | 3,103,000 | 3001 | 929000 | 0 | 1024 |
| desc50000 | 100 | 100000 | 0.062 | 15.300 | 30.447 | 3,284,450 | 3001 | 831997 | 0 | 1024 |
| asc500 | 1000 | 100000 | 0.157 | 0.157 | 20.868 | 4,792,050 | 601 | 905800 | 0 | 4096 |
| desc500 | 1000 | 100000 | 0.168 | 0.168 | 18.375 | 5,442,070 | 601 | 806397 | 0 | 4096 |
| asc50000 | 1000 | 100000 | 0.225 | 9.252 | 18.936 | 5,281,030 | 301 | 902900 | 0 | 8192 |
| desc50000 | 1000 | 100000 | 0.193 | 8.344 | 16.958 | 5,896,820 | 301 | 803197 | 0 | 8192 |
| asc500 | 10000 | 100000 | 0.154 | 0.154 | 20.897 | 4,785,330 | 601 | 905800 | 0 | 4096 |
| desc500 | 10000 | 100000 | 0.119 | 0.119 | 18.323 | 5,457,560 | 601 | 806397 | 0 | 4096 |
| asc50000 | 10000 | 100000 | 1.815 | 8.399 | 16.725 | 5,979,120 | 31 | 900290 | 0 | 131072 |
| desc50000 | 10000 | 100000 | 1.463 | 7.094 | 14.195 | 7,044,920 | 31 | 800317 | 0 | 131072 |
| asc500 | 50000 | 100000 | 0.129 | 0.129 | 20.039 | 4,990,380 | 601 | 905800 | 0 | 4096 |
| desc500 | 50000 | 100000 | 0.123 | 0.123 | 18.244 | 5,481,370 | 601 | 806397 | 0 | 4096 |
| asc50000 | 50000 | 100000 | 8.121 | 8.121 | 16.214 | 6,167,650 | 7 | 900058 | 0 | 524288 |
| desc50000 | 50000 | 100000 | 6.721 | 6.721 | 13.721 | 7,287,960 | 7 | 800061 | 0 | 524288 |

The next table uses the median total of three broad repeats on the
smaller sets and one at 1M. All use 1000 IDs per chunk. Q14 uses the
origin captured before ingestion, with L at 99,900 or 50,000 and U at
100,000. It exhausts the selected interval through the increment API.

| Layout / run | Chunk | Hits | First ms | Page ms | Total ms | IDs/s | SQL | VM | Sorts | Peak B |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| A 10000 | 1000 | 10000 | 8.243 | 83.289 | 83.290 | 120,063 | 31 | 120326 | 0 | 8192 |
| D 10000 | 1000 | 10000 | 0.332 | 3.206 | 3.206 | 3,119,270 | 31 | 100260 | 0 | 8192 |
| E 10000 | 1000 | 10000 | 0.229 | 1.903 | 1.903 | 5,255,230 | 31 | 90289 | 0 | 8192 |
| v5 10000 | 1000 | 10000 | 0.206 | 1.875 | 1.875 | 5,334,350 | 31 | 90290 | 0 | 8192 |
| A 100000 | 1000 | 100000 | 6.129 | 355.099 | 728.346 | 137,297 | 301 | 1203296 | 0 | 8192 |
| D 100000 | 1000 | 100000 | 0.306 | 16.324 | 32.428 | 3,083,770 | 301 | 1002600 | 0 | 8192 |
| E 100000 | 1000 | 100000 | 0.280 | 9.699 | 19.293 | 5,183,150 | 301 | 902899 | 0 | 8192 |
| v5 100000 | 1000 | 100000 | 0.213 | 9.610 | 19.387 | 5,157,980 | 301 | 902900 | 0 | 8192 |
| A 1000000 | 1000 | 1000000 | 0.767 | 35.014 | 762.354 | 1,311,730 | 3001 | 12032996 | 0 | 8192 |
| D 1000000 | 1000 | 1000000 | 0.292 | 12.555 | 238.471 | 4,193,380 | 3001 | 10026000 | 0 | 8192 |
| E 1000000 | 1000 | 1000000 | 0.266 | 10.111 | 219.058 | 4,565,010 | 3001 | 9028999 | 0 | 8192 |
| v5 1000000 | 1000 | 1000000 | 0.216 | 9.285 | 193.181 | 5,176,480 | 3001 | 9029000 | 0 | 8192 |
| A Q14 | 1000 | 100 | 0.802 | 0.802 | 0.802 | 124,703 | 4 | 1232 | 0 | 1024 |
| v5 Q14 | 1000 | 100 | 0.076 | 0.076 | 0.076 | 1,310,740 | 4 | 932 | 0 | 1024 |
| A Q14 | 1000 | 50000 | 7.663 | 364.481 | 364.481 | 137,181 | 151 | 601649 | 0 | 8192 |
| v5 Q14 | 1000 | 50000 | 0.200 | 9.622 | 9.623 | 5,196,120 | 151 | 451453 | 0 | 8192 |

### Q15 navigation and continuation

Navigation uses the broad query plus `severity >= @error` with page
size one. Seek is a separate 100-ID strict history request measured
in a reproduction run. All anchors are exclusive. A and v5 reached
the same targets. Values in milliseconds.

| Anchor | Direction | Match | A nav | v5 nav | Seek hits | A seek | v5 seek |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 100 | forward | 222 | 1.600 | 0.065 | 100 | 1.097 | 0.117 |
| 100 | backward | 95 | 683.273 | 0.045 | 99 | 822.067 | 0.086 |
| 50000 | forward | 50058 | 2.468 | 0.067 | 100 | 1.006 | 0.059 |
| 50000 | backward | 49858 | 358.717 | 0.065 | 100 | 451.575 | 0.057 |
| 99900 | forward | 99906 | 0.865 | 0.044 | 100 | 1.019 | 0.057 |
| 99900 | backward | 99822 | 1.999 | 0.050 | 100 | 1.687 | 0.060 |

The W4.2 backward WHERE included both `id <= H` and `id < P`.
SQLite could restart at H every time. On the 10k blob set, 100-ID
chunks and 500-ID pages, descending A needed 3,102,995 VM steps
and 4.00 s. E with the old SQL still needed 2,577,598 steps and
33.4 ms. Native v5 used 83,197 steps and 2.95 ms. Therefore the index
alone would leave repeated work. Avoided repeating the worst quadratic
cases above 10k on old SQL. At 100k all chunk and page combinations
were exhausted in both directions on v5.

The outer backward predicate now uses `id <= min(H, P - 1)`. Validated
integer 0 ≤ P ≤ H makes subtraction safe, including P zero and H at
INT64_MAX. This is exactly the intersection of the former bounds.
Nested relations keep H. The change does not rewrite user expressions.
An error above P can still determine an earlier result.

### Generator review

Q1 repeats a lower bound in the shared scope and the original predicate,
but uses one slot for both. Removing either in general would require a
proof for nullable expressions, chains, independent strict endpoints and
nested visibility. Keep both. Calendar calls and computed scalar values
can repeat, but factoring them out could change NULL or evaluation
behavior. Preserve exact mixed numeric comparisons, source offsets,
projection pruning and attachment-length handling. Q12 and Q13 project
only required fields and the tie-break ID. A cross-call materialization
would need a lifetime and freshness policy across retention.

Over 500 iterations on v5 preparing and finalizing a 100-ID Q1 alone
cost 8.56 µs against 33.92 µs for the whole short request (A 9.11 and
630.72 µs). Preparation matters for tiny requests. This comparison does
not isolate generation or predict exact cache savings. No statement
cache added. Keep deterministic parameter slots, short transactions and
release on all paths. Re-evaluate bounded reuse with an RPC workload.

## Ordered event retrieval

Mean milliseconds per get_events over ten calls after a warm-up. 4 MiB
aggregate limit, 1000 positions, 64 distinct IDs per SQL group capped
by the connection's variable limit. Sparse uses a fixed stride, random
shuffles that set with seed 42, repeats cycle through five IDs, missing
starts above H. Blob targets the 100 attachment-bearing positions on
the 10k dataset and cycles when necessary. Only metadata is returned.
The byte column counts distinct owned event data for random v5 requests.

| IDs | A random | v5 random | v5 bytes | Adjacent | Sparse | Repeat | Missing | A blob | v5 blob |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | 0.041 | 0.025 | 1318 | 0.030 | 0.025 | 0.025 | 0.024 | 0.049 | 0.026 |
| 10 | 0.153 | 0.058 | 9912 | 0.057 | 0.065 | 0.044 | 0.040 | 0.277 | 0.072 |
| 50 | 0.630 | 0.208 | 42174 | 0.205 | 0.205 | 0.039 | 0.130 | 1.889 | 0.961 |
| 100 | 1.291 | 0.420 | 77788 | 0.390 | 0.411 | 0.050 | 0.233 | 3.856 | 1.848 |
| 500 | 7.082 | 1.842 | 373410 | 1.183 | 1.857 | 0.052 | 0.433 | 3.815 | 1.827 |
| 1000 | 14.119 | 3.429 | 754740 | 2.104 | 3.408 | 0.070 | 0.613 | 3.825 | 1.847 |

A separate grouping sweep reuses each full-width statement within one
call and prepares a shorter tail. It binds and steps the actual lookup
projection for 1000 distinct sparse IDs ten times without C++ event
decoding. Compare within a column. Rebuilt A from the recorded commit,
tested native v5, and repeated with the project's SQLite archive. The
latter is a planner and sensitivity check because its compile flags can
differ from the distribution's.

| Width | A ms | v5 ms | v5 project SQLite 3.53.4 ms |
| --- | --- | --- | --- |
| 16 | 13.080 | 2.304 | 1.813 |
| 32 | 13.660 | 2.034 | 1.781 |
| 64 | 14.124 | 2.285 | 1.851 |
| 128 | 14.873 | 2.702 | 2.007 |
| 256 | 17.316 | 3.476 | 2.405 |

Keep 64. Wider groups did not justify extra preparation or memory.
The small differences among narrower widths are sensitive to version
and cache state. Neither ordering nor duplicate sharing requires a
payload sort. Reproduction also gave 836 ms for A Q1 versus 22.4 ms for
v5. SQLite 3.53.4 chose events_cover for Q1 and Q4 on v5 and completed
Q1 in 27.5 ms. These samples do not claim the preliminary in-memory
SQLite 3.55 result applies universally.

### Final build confirmation

A fresh run after consolidating schema validation used
`DATASETS="100000:mixed:500 2000000:small:1000"` and the native driver.
The same 100k result took 0.234 ms for first delivery and 21.94 ms
to exhaust. The 2M short-message extension took 0.238 ms to deliver
1000 IDs and 405 ms in total (4.94 million IDs/s, 6001 statements,
18,058,000 VM steps, zero sorts, peak vector 8192 bytes). Q4 returned
999,698 IDs. The file occupied 450,908,160 bytes. Ingestion reached
149,501 events/s. The mixed rerun achieved 60,777 events/s during
other build activity. Write rates vary more than selection times.

## Regression and next steps

- W43-A/B/C/G — [persistence tests](../tests/daemon/test_sqlitedatabase.cpp)
  cover new state, file copies, replacement, independent creation,
  interrupted transactions, interleaved sources, duplicates and collisions,
  committed retry, exhaustion, deletion, reopening and incompatible files.
  Variants exercise BINARY, key order, missing and extra columns, partial
  or non-unique indexes, version mismatch and malformed UUIDs.
- W43-D/E/F/H — [execution tests](../tests/query/test_execution.cpp)
  and [SQL tests](../tests/query/test_sql.cpp) exercise nonchronological
  sparse events, strict endpoints, severity, local time, nested backward
  navigation, foreign retries and increments, read cleanup, complete
  payload order, shared duplicate objects, limits, oversized rows,
  metadata, attachment slices and index search properties. No timing
  gates or complete plan text comparisons.
- W43-I — CTest on the final tree, including existing language phases,
  ring and client behavior, UTC schedules, collector and diagnostics.
  All 38 tutorial programs ran in every SQLite-enabled configuration.

| Configuration | Passed |
| --- | --- |
| Windows x64 MinGW Debug | 531/531 |
| Windows x64 MinGW Release | 531/531 |
| Windows MSVC x86 Release, SQLite disabled | 310/310 |
| Windows MSVC x86 Release with SQLite | 531/531 |
| Linux x64 Debug | 536/536 |
| Linux x64 Release | 536/536 |
| Linux x64 ASan | 536/536 |
| Linux x64 UBSan | 536/536 |

Also built the Windows x64 Release client, daemon and SQLite query
library with testing disabled. The portable x86 suite cannot verify
SQLite behavior. The full x86 configuration covers it separately.

For RPC, transmit the UUID in canonical byte order together with a signed
64-bit watermark. Bind page tokens to database, query and immutable inputs.
Distinguish identity mismatch from expiration and resource limits. Return
the expected UUID with payload and attachment requests or bind those
operations to a validated session. Preserve ordered missing positions,
use shorter caller ID lists on limit errors and acknowledge increments
only after processing. Cache by (database_id, ingestion_id). On mismatch
clear cursors and caches. Known restores and independently advanced
copies require a separate lineage decision even when the UUID matches.
The UUID is neither authentication nor proof of continuous history.
No transport or viewer was implemented.

## Changed files

Relative to W4.2 at `5fe5320`. The four generated review bundles stay outside version control.

### Modified files

~~~text
.gitattributes
CMakeLists.txt
README.md
docs/README.md
docs/adr/0007-database-local-event-ingestion-sequence.md
docs/adr/0019-preservation-of-original-event-utc-offsets.md
docs/adr/README.md
docs/source-offsets.md
docs/viewer-design.md
docs/viewer-navigation.md
docs/weaveql-identifier-verification.md
docs/weaveql-query-execution.md
docs/weaveql-sql-generation.md
openspec/config.yaml
openspec/specs/sqlite-persistence/spec.md
openspec/specs/weaveql-execution/spec.md
openspec/specs/weaveql-sql/spec.md
src/daemon/database.hpp
src/daemon/sqlitedatabase.cpp
src/daemon/sqlitedatabase.hpp
src/daemon/sqliteretention.hpp
src/daemon/sqliteschema.cpp
src/daemon/sqliteschema.hpp
src/daemon/sqlitestatement.hpp
src/query/executor.hpp
src/query/sqliteexecutor.cpp
src/query/sqliteexecutor.hpp
src/query/sqlitegenerator.cpp
tests/daemon/test_collector.cpp
tests/daemon/test_sqlitedatabase.cpp
tests/query/test_execution.cpp
tests/query/test_sql.cpp
~~~

### Added files

~~~text
docs/adr/0021-sqlite-event-layout.md
docs/adr/0022-persistent-database-identity.md
docs/sqlite-performance.md
openspec/changes/archive/2027-01-01-measure-sqlite-layout-and-bind-query-origins/.openspec.yaml
openspec/changes/archive/2027-01-01-measure-sqlite-layout-and-bind-query-origins/design.md
openspec/changes/archive/2027-01-01-measure-sqlite-layout-and-bind-query-origins/proposal.md
openspec/changes/archive/2027-01-01-measure-sqlite-layout-and-bind-query-origins/specs/sqlite-persistence/spec.md
openspec/changes/archive/2027-01-01-measure-sqlite-layout-and-bind-query-origins/specs/weaveql-execution/spec.md
openspec/changes/archive/2027-01-01-measure-sqlite-layout-and-bind-query-origins/specs/weaveql-sql/spec.md
openspec/changes/archive/2027-01-01-measure-sqlite-layout-and-bind-query-origins/tasks.md
scripts/benchmark_sqlite.sh
src/databasestate.hpp
tests/benchmarks/sqlite.cpp
~~~
