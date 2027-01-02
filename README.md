# LogWeaver

**High-performance, fault-tolerant logging for software developers.**

LogWeaver is designed for applications where logging overhead matters,
failures are difficult to reproduce, and understanding what happened
requires reconstructing events across multiple processes and threads.

## Why LogWeaver?

Some of the most valuable diagnostic information is generated just before
a failure — precisely when conventional logging mechanisms may become
unreliable.

An application crashes before flushing its output. A logging service
becomes unavailable. A burst of debug messages pushes important events
out of a rotating log. Several processes report related events, but their
timestamps alone are insufficient to establish the order in which they
occurred.

And sometimes, adding enough logging to investigate a problem changes
the timing of the application so much that the problem disappears.

LogWeaver addresses these problems by separating event recording from
event collection, persistent storage and analysis.

## How it works

Applications write structured binary events directly into shared,
memory-mapped ring buffers through a lightweight client library.
A separate daemon collects these events and stores them in a database.

The application has no database or network dependencies and can continue
recording events while the collection service is unavailable.

## Design principles

- **Low overhead.** Normal writes require no heap allocation, database
  access or communication with a logging service.
- **Bounded storage.** Preallocated ring buffers keep the application's
  logging footprint predictable.
- **Independent retention by severity.** A flood of debug messages cannot
  overwrite critical events stored in a separate ring.
- **Consistent event ordering.** A shared monotonic counter establishes
  recording order across all processes and threads using the same storage.
- **Fault tolerance.** Record checksums, redundant metadata and automatic
  recovery help preserve diagnostic information after crashes and
  interrupted writes.
- **Structured events.** Every event carries its origin, timing
  information, severity, tag and message, with optional binary attachments.
- **Separation of concerns.** Applications record events. The daemon
  handles collection, database transactions, integrity checks and recovery.
- **Cross-platform support.** Windows, Linux and macOS, with a C ABI
  and a C++20 interface.

## Current status

LogWeaver is under active development.

The current implementation supports local event collection and persistent
SQLite storage. Additional database backends, distributed logging, time
synchronization and a [native desktop viewer](docs/viewer-design.md) are planned.
[V0](docs/viewer-index.md) provides chronological ordering and headless
viewport anchors for materialized results. [V0.1](docs/viewer-prefetch.md) adds
bounded local body caches and asynchronous prefetch. [V0.1.1](docs/viewer-prefetch.md#preview-and-settling)
adds cache-only navigation and automatic recovery after local pressure.
The [viewer navigation design](docs/viewer-navigation.md) describes relative
scrolling, search and live updates. [V0.2](docs/viewer-architecture.md)
records the future Qt Widgets architecture and [multi-window interactions](docs/viewer-interaction.md).
The [query optimization workflow](docs/query-optimization.md) is deferred beyond the MVP.

The client library is available under the **Apache License 2.0** and can
be used in proprietary applications. The daemon is licensed under
**GPLv3**.

## Writing your first event

The first write opens `events.lw` and creates it if needed. Call
`initialize()` explicitly to check startup status before writing.

```cpp
#include <logweaver/logger.hpp>

void received(std::span<const std::byte> bytes)
{
    using namespace logweaver;
    write(Severity::info, "network", "Packet received",
          {"application/octet-stream", bytes});
}
```

See the complete [C](examples/logger.c) and [C++](examples/logger.cpp)
examples. Both APIs return a status that callers may ignore. Success is
`LOGWEAVER_OK` in C and `logweaver::Status::ok` in C++. Errors stay inside
the ABI. A failed initialization can be retried.

## Storage

Set `LOGWEAVER_HOME` to a writable directory, or use
`LOGWEAVER_PORTABLE=1` to store files in `logweaver/` beside the program.
The home setting takes priority. Otherwise the client uses system locations.
Choose these settings before the first call and keep them stable while
logging. The [example logweaver.conf](examples/logweaver.conf) matches
the built-in defaults.

| Ring | Size | Severity |
| --- | ---: | --- |
| 0 | 1 MiB | system (internal only) |
| 1 | 4 MiB | fatal, critical |
| 2 | 8 MiB | error |
| 3 | 16 MiB | warning |
| 4 | 32 MiB | info |
| 5 | 64 MiB | debug, trace |

Only a new file uses these defaults or the INI file. Existing storage
retains its partition and routing. See [storage configuration and
deployment](src/storage/README.md) for paths, permissions and recovery.

## Calls and lifetimes

- Text and attachment lengths are byte counts. Embedded zeros are preserved.
  Keep each buffer readable and unchanged until the call returns. C callers can pass
  `NULL, 0` for an empty field. Each record must fit its selected ring.
- Before locking storage for a write, the client reads one byte at each
  page-size interval and the last byte of each input range. This can move
  page faults outside the critical section. It cannot validate pointers
  or guarantee that pages stay resident.
- The client records the process ID, native thread ID, host, executable
  name, current storage time base and boot-relative monotonic nanoseconds.
  The shared event counter orders records.
- Initialization is thread-safe. After the first success the client keeps
  its process metadata and storage mapping until process exit, including
  while other static objects are being destroyed. Changing the environment
  or configuration does not redirect an initialized client.
- Normal writes allocate no heap memory and take only the storage mutex.
  Keep the shared library loaded for the lifetime of the process.

## POSIX prefork workers

Initialize the client in a single-threaded parent before calling `fork()`.
Either `initialize()` or the first successful write does this. Fork between
logging calls, with no storage lock held. Parent and child can then log to
the inherited mapping using the same interprocess mutex and event counter.
Repeated and nested forks are supported. Each child refreshes its own cached
PID without reopening storage. If handler registration fails, initialization
returns `Status::platform_error` and can be retried.

When a **multithreaded** process calls `fork()`, the child must restrict
itself to async-signal-safe operations until a successful `exec()`. Neither
logging nor initialization is async-signal-safe. Do not call them from the
child before exec, including from other fork handlers. Use `_exit()` if
exec fails. See [pthread_atfork(3)](https://man7.org/linux/man-pages/man3/pthread_atfork.3.html).
Only use regular `fork()` for prefork logging. Calls that bypass the
registered handlers, such as `_Fork()` or a raw system call, cannot refresh
the cached PID.

## Running logweaverd

The daemon runs one instance per storage. Opening storage must succeed.
Lifecycle and failure diagnostics use system severity. If a diagnostic
cannot be recorded, startup and graceful shutdown can still succeed.
The daemon collects all rings into SQLite on its application thread.
The daemon and its tests use SQLite from Conan. The client has no SQLite
dependency. With a C++20 Conan profile and Ninja, build the daemon from
the source directory.

```sh
conan install . -s build_type=Debug --build=missing
cmake --preset conan-debug
cmake --build --preset conan-debug --target logweaverd
cmake --install build/Debug --component daemon --prefix build/daemon
```

For the supplied Windows MinGW 15 profile, use
`conan install . -pr:h ./profiles/mingw15 -pr:b ./profiles/mingw15 --build=missing`
as the first command.

Use the same [storage settings](src/storage/README.md) for every command.
`LOGWEAVER_HOME` takes precedence over `LOGWEAVER_PORTABLE=1`, followed by
system defaults. In portable mode, executables share a storage when they
are in the same directory. Use an absolute home for services.

| Command | Behavior |
| --- | --- |
| `logweaverd --foreground` | Run until stopped. Use this under systemd, launchd or a container supervisor. |
| `logweaverd --daemon` | Launch in the background and wait for successful startup or failure. |
| `logweaverd --status` | Check whether the selected instance is ready for control. |
| `logweaverd --stop` | Request shutdown. A successful return means the request was sent. |
| `logweaverd --help`, `logweaverd --version` | Print usage or version without opening storage. |

Exit codes are 0 for success, 1 for startup or runtime failure, 2 for
invalid arguments, 3 for no running instance and 4 for a duplicate launch.
Without arguments the default is foreground, except when Windows starts
the process as a service.

On Linux and macOS, the background launcher detaches before opening storage.
SIGINT, SIGTERM and the owner-only control FIFO request the same graceful
shutdown. The system releases the instance lock on process death. Keep
`events.lw.lw-daemon` and `events.lw.lw-daemon.stop` reserved beside the
storage. The directory must support local file locks and FIFOs. Use the
daemon account for control commands and protect the directory against
replacement by untrusted users.

Windows standalone mode supports Ctrl+C and Ctrl+Break. The background
process runs without a console window and reports readiness or startup
failure over a dedicated pipe. Standard output and error are redirected
to NUL in the background process. The stop event uses the instance
file's identity across sessions and the launching account's default ACL.
For native service hosting, run these commands in an elevated Command
Prompt, adjusting the absolute path. Register the executable without
arguments so it can connect to the service controller.

```bat
sc.exe create LogWeaver binPath= "C:\LogWeaver\logweaverd.exe" start= demand
sc.exe start LogWeaver
sc.exe query LogWeaver
sc.exe stop LogWeaver
```

The service account needs access to the selected data directory. The SCM
service environment can differ from your interactive shell. For MinGW
builds, deploy the compiler runtime DLLs installed alongside the executable.

### Where to find daemon diagnostics

Look first in the local SYSTEM ring and, after collection, in SQLite.
Ordinary lifecycle, recovery and collection messages go to SYSTEM first.
When a message cannot be recorded, the daemon makes one external attempt.
Operator errors such as a database outage or a consistency failure also go
directly to the operator, even when the local record succeeds.

| Execution mode | Secondary destination |
| --- | --- |
| Foreground on any platform | Inherited standard error, including redirection by the shell or supervisor |
| Linux background | Local [syslog](https://man7.org/linux/man-pages/man3/syslog.3.html), facility `daemon`, identity `logweaverd`. On systems that collect it in the journal, try `journalctl -t logweaverd`. |
| macOS background | Local [syslog](https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man3/syslog.3.html). Search Console for `logweaverd`. Visibility depends on system logging policy. |
| Windows background or service | Event Viewer → Windows Logs → Application. Filter by source `LogWeaver`, event ID 1. |

For formatted Windows descriptions, register the [event source](https://learn.microsoft.com/en-us/windows/win32/eventlog/event-sources)
at deployment with an `EventMessageFile` resource for ID 1 accepting one
insertion string (`%1`). Service registration alone does not supply that
resource. With an [unregistered source](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-registereventsourcew)
Windows can use the Application log, but Event Viewer may lack a description.
Check event details for the message. The daemon never installs a source or
changes system logging settings.

External delivery runs synchronously after releasing storage. The OS may
filter or discard a message even if the call succeeds. If both destinations
are unavailable, lifecycle notices, repair details, collector reports and
operator errors can be lost. Startup replies, service status and exit codes
remain independent. See [ADR 0005](docs/adr/0005-standalone-daemon-diagnostic-delivery.md).

## Collection settings

Place [logweaverd.conf](examples/logweaverd.conf) next to `logweaver.conf`.
The daemon reads it at startup. A missing file or omitted settings use
the following defaults.

```ini
[database]
driver = sqlite
directory = database
retention_days = 0
maintenance_budget_ms = 50

[collector]
interval_ms = 1000
```

Relative directories resolve under the LogWeaver data directory. Absolute
paths are also supported. The daemon creates the database directory on
demand. Both millisecond settings accept values from 1 to 2147483647.
`retention_days` is a nonnegative integer. Unsupported drivers, duplicate
or unknown settings and invalid values prevent startup.

The first pass runs immediately. After each pass or database failure the
daemon waits for the configured interval. A database outage does not
prevent startup. SQLite waits up to 100 ms for short-lived locks.
The daemon reports the first failure, reopens SQLite
and reloads the committed checkpoints on retry. It reports recovery once
after a complete pass succeeds. During a prolonged outage the rings can
evict unread records. An incoming identity collision does not start an
outage. The daemon continues the pass and stays connected.

Shutdown interrupts the wait and lets a running pass finish. No final
pass is started. The next launch collects surviving records including
the previous shutdown diagnostic.

## SQLite event storage

The daemon stores events and per-ring checkpoints in `logweaver.db` in the
configured directory. SQLite uses write-ahead logging (WAL) with
`synchronous=FULL`. A separate reader can keep its view of the database
while the daemon commits new events. SQLite manages the companion
`-wal` and `-shm` files. Use the SQLite backup API for live backups.

<a id="version-1-compatibility"></a>

### Pre-release format compatibility

Development builds support **local storage v8 and SQLite schema 5** only.
[ADR 0010](docs/adr/0010-pre-release-persistent-format-compatibility-policy.md)
requires explicit versioning. Backward compatibility and migrations become
requirements with the first stable public release.

Rebuild all clients and stop old writers before switching versions. Public
and stored severity codes now increase from trace (0), debug (1), info (2),
warning (3), error (4), critical (5) and fatal (6) to internal system (7).
The one-byte width and named routes are unchanged. Old binaries would send
the wrong levels. See [ADR 0009](docs/adr/0009-ascending-severity-codes.md).

Keep incompatible files separately and start with a fresh directory.
Use matching old binaries to read historical data. LogWeaver leaves
incompatible files in place without conversion or deletion. An unsupported
ring version returns `unsupported_version`. Normal interrupted-write recovery
still applies to v8. An unsupported or inconsistent database returns a
database error, including a nonempty unversioned database.

The daemon initializes an empty database (user_version 0, no schema objects)
directly with the event and checkpoint tables, three event indexes, a new
database UUID, a zero `last_ingestion_id` watermark and `PRAGMA user_version=5`
in one transaction. See the [SQLite measurements](docs/sqlite-performance.md).

Reopening version 5 validates the committed schema in a read transaction
without trial writes. SQLite [metadata](https://www.sqlite.org/pragma.html#pragma_table_xinfo)
and [stored definitions](https://www.sqlite.org/schematab.html) establish
the required columns, keys, indexes and constraints. All tables are STRICT.
Checkpoints retain WITHOUT ROWID. Events use an explicitly assigned
`ingestion_id INTEGER PRIMARY KEY`. Require these non-partial indexes
with ordinary BINARY keys in the listed order, ignoring direction and
auxiliary rowids.

- Unique `events_identity(storage_id, counter)` for source identity
- `events_utc_ns(utc_ns)` for expiration and time intervals
- `events_cover(ingestion_id, utc_ns, severity)` for ordered index entry selection

The singleton `database_state` has an integer primary key constrained to 1,
a nonnegative watermark and a 16-byte platform UUID. Read both values
together with `database_state()`. A new file receives a new UUID even at
the same path. A physical copy or restore retains it. See
[database identity](docs/adr/0022-persistent-database-identity.md) for
reconnection and fork limitations.
Missing or inconsistent state and unsupported layouts cause a database
error. The daemon never reconstructs a lost watermark from surviving events.

The daemon compares the event and state definitions by SQL token. Spacing,
line breaks, indentation, keyword case, SQL comments outside literals and
one optional final semicolon may vary. Token boundaries, internal semicolons,
operators, numbers and quoted strings remain significant. Reordered constraints,
alternate quoting and rewritten expressions can fail validation.

### Event persistence

The daemon inserts each validated snapshot directly into `events` and
updates its ring's checkpoint in the same transaction. A failed transaction
leaves both unchanged. On retry, a unique key conflict on
`(storage_id, counter)` triggers a comparison of the original record CRC.
A match is a silent, idempotent retry. If the incoming CRC differs,
the daemon keeps the existing event and its original ring, discards the
conflicting input and continues with later events in the same transaction.
Neither the timestamp nor the ring changes the identity. After commit,
the collector reports collisions in a bounded SYSTEM diagnostic per
affected ring, with a representative counter, both CRCs and a count.

The [source offset schedule](docs/source-offsets.md) supplies signed minutes
at event creation. Explicit or lazy client initialization can seed the
schedule. The daemon maintains it. Normal writes only consult mapped bytes.
The 103-byte record header includes the offset under the payload CRC.
Missing coverage is allowed and yields SQL NULL in `utc_offset_minutes`.

The `utc_ns` index orders events by `time_base + monotonic_ns`, in
nanoseconds since the Unix epoch. The `ring` column
stores the source ring index. All events in a snapshot share a single
`received_ns` sample of Unix time in nanoseconds. The UUID is a 16-byte blob,
high half first, both halves big-endian. Text fields retain their original
byte lengths, including embedded zeros. Attachments use a BLOB column.

Numeric columns use signed 64-bit SQLite INTEGER values. A counter or ring
index above INT64_MAX fails the operation before any events are written.
An out-of-range PID, TID, time component or UTC sum replaces the event with
a system diagnostic tagged `logweaverd` in the same transaction. Its message
lists the invalid fields and original values. Invalid components are stored
as zero. Representable source fields and the attachment are preserved.

If the event time is invalid, the diagnostic uses `received_ns` for its UTC
time. Every row carries the original record's `record_crc`, including
replacement diagnostics. These numeric conversion diagnostics stay in SQLite.

### Database-local ingestion order

Use `(storage_id, counter)` for source identity, `utc_ns` for event time
and `ingestion_id` for insertion order in **this database**. Each new row,
including each replacement diagnostic, receives a unique positive integer.
The same event can receive different numbers in different databases.
These numbers do not affect original records, CRCs or source counter floors.

The singleton `database_state.last_ingestion_id` starts at zero.
After `BEGIN IMMEDIATE` the daemon reads it once and assigns numbers from
1 in snapshot iteration order. Only successful insertions advance the local
value. The daemon updates the watermark once if any row was inserted and
commits it with the events and checkpoint. Empty input skips both statements.
Duplicates and discarded collisions consume no number. At INT64_MAX they
still work, but needing another number rolls back the entire transaction.
Retry can reuse uncommitted numbers. UTC retention leaves gaps and preserves
the watermark even if all rows expire.

The integer primary key supports strict page boundaries.
Bind the last returned number (initially 0), a captured upper watermark
and the page size. A page can end inside a single transaction.

```sql
SELECT storage_id, counter, utc_ns, ingestion_id, message
FROM events
WHERE ingestion_id > ?1 AND ingestion_id <= ?2
ORDER BY ingestion_id ASC
LIMIT ?3;
```

For open-ended forward pages use `ingestion_id > ?1` in ascending order.
For backward pages use `ingestion_id < ?1` in descending order, starting
with an inclusive upper watermark for the first page. A fixed
`ingestion_id <= ?1` excludes subsequent insertions even for late events.
Use one SQLite read transaction if rows must also survive concurrent cleanup
throughout traversal. See [ADR 0007](docs/adr/0007-database-local-event-ingestion-sequence.md).

### Retention

Automatic expiration is disabled by default. Set `retention_days` to a
positive number to keep that many full UTC calendar days plus today.
For example, with `retention_days = 7` on June 10, events from June 3
00:00 UTC onward are kept. The cutoff is calculated once per UTC day.
Cleanup uses `utc_ns`, so a late arrival can expire on the same pass.

After a successful collection pass, the daemon uses the `utc_ns` index
to select up to 5,000 of the oldest eligible ingestion IDs into a reusable
buffer. It closes the query and deletes each event by primary key within
the same transaction. An empty batch takes no writer lock.

The daemon checks for shutdown and enforces `maintenance_budget_ms` between
batches. A single transaction can exceed the budget. The next pass collects
new events before resuming cleanup. SQLite reuses freed pages. The daemon
never runs a full `VACUUM`, so deleting events need not shrink the file.

### Recovery

Recovery after unexpected power loss is best effort. Individual events
can be lost. The mapped file can lag behind SQLite even when both are
structurally valid. Writers may reuse counters before the daemon reconnects.
Normal writes require neither a database query nor a synchronous file flush.
Restoring an old mapped file is unsupported.

Each ring retains a checkpoint indefinitely. It records the greatest
processed counter, including duplicates and discarded collisions, with the
authoritative CRC from committed history. A retry never recreates missing
events at or below that ring's checkpoint. A lower counter in another ring
can still be unread. An exact checkpoint in any ring provides evidence even
after expiration. Once both the event and its exact CRC are gone, a reused
identity below a checkpoint may be indistinguishable from an expired retry.

For example, after expiration, ring A's checkpoint may be the only durable
evidence for counter 1. The collector remembers that CRC during the first
pass, even if A advances to 2 before ring B presents a conflicting 1.
If B's transaction fails and the collector is rebuilt, that temporary
evidence is lost. With no surviving row or exact checkpoint and B's own
checkpoint still below 1, B's event can then be accepted as new. This
does not overwrite a surviving event or prevent further collection.

On each connection the collector reconciles the global counter against
the maximum surviving event or checkpoint for the storage UUID. It raises
a rolled-back counter under the storage lock, even after complete expiration.
It checks live history through that floor, including records older than a
matching checkpoint, and reports incoming conflicts without blocking startup.
This takes one scan of the copied history and up to one indexed event lookup
per relevant record plus checkpoint checks. Ordinary passes use incremental
snapshots. Contradictory durable CRCs, such as a checkpoint disagreeing with
its own database event, still stop synchronization.

The collector checks snapshots outside the lock. If it detects corruption,
it immediately validates the live mapping, repairs it if necessary and
retries with a fresh copy. The retry uses the current v8 format.

After an actual repair, the recovering process tries to record a SYSTEM
event with the reason, affected rings, counts and counter changes. Reports
never evict survivors. The client silently drops unavailable diagnostics.
Check the returned status. A failed repair leaves recovery pending. See
[local client diagnostics](docs/adr/0004-local-client-diagnostics.md) and
[daemon destinations](#where-to-find-daemon-diagnostics).

## WeaveQL analysis, SQL generation and execution

The [internal C++ module](src/query/) accepts [textual WeaveQL](docs/weaveql-language.md) and programmatic IR. A main
predicate selects complete events and must supply a lower bound on `time`
(the stored `utc_ns`). For example, `$NOW - 5m <= time AND severity >= @error`
selects recent errors. The analyzer keeps the time expression symbolic.
Nested selections inherit that scope and can filter, sort and limit events
locally. Aggregates take explicit sequences. See the [event model](docs/adr/0008-event-oriented-weaveql-query-model.md).

[Calendar comparisons](docs/weaveql-temporal-semantics.md) use the caller's
fixed UTC offset in signed minutes (−1439 to +1439, default zero). A date
can bound the history. A recurring time of day needs a separate lower bound.
Durations always measure elapsed time. No timezone database is required.

The [SQL generator](docs/weaveql-sql-generation.md) compiles an analyzed
program and caller-supplied coordinates into a parameterized SQLite SELECT.
It supports historical pages, incremental intervals and navigation filters.
The [local C++ executor](docs/weaveql-query-execution.md) returns owned
chunks of ingestion IDs paired with original UTC nanoseconds. Use `get_events()` to load complete records in request order,
including attachment format, size and optional source offset. Read binary
content separately with `read_attachment()`. See [W4.2 verification](docs/weaveql-identifier-verification.md).
Use `time.date` for the execution calendar and `local_time.date` for each
event's original source calendar. See [worked examples](docs/weaveql-examples.md)
and [W4 verification](docs/weaveql-language-verification.md).
External deployment and the graphical viewer remain future work.

## Local query RPC experiment

The [single-process daemon](docs/adr/0025-single-process-daemon.md) can
host [query RPC](docs/rpc-protocol.md) on **127.0.0.1 only**. This is
experimental and unauthenticated. Anyone able to reach that local port
could read events and attachments. Use isolated test homes and synthetic
data only. The logging library remains independent of the RPC build.

Both switches default off. Configure CMake with
`-DLOGWEAVER_BUILD_RPC=ON` and a matching Cap’n Proto 1.6.1 package.
In `logweaverd.conf` opt in explicitly.

```ini
[rpc]
enabled = 1
```

The operating system assigns a port. The foreground daemon reports it
on standard error. Startup readiness still describes collection and
control. See [N2.2 timestamp measurements](docs/rpc-n22-verification.md),
[N2.1 viewer measurements](docs/rpc-n21-verification.md) and
[N2 verification and build options](docs/rpc-n2-verification.md)
for the separate tests, Python probe and measured limitations.

## Build and install the client

The client supports 32-bit and 64-bit applications with eight-bit bytes,
the required fixed-width integers, a C++20 compiler and native platform
libraries. The **entire** local file must fit the application's pointer
difference, size and file limits. On conventional 32-bit builds that is
at most 2 GiB minus one byte, including metadata and all rings. Available
contiguous address space can be smaller. See the [memory model](docs/adr/0003-supported-memory-model.md)
and [deployment rules](src/storage/README.md#deployment) before sharing files.

Target families include Windows, Linux and macOS on x86-64 and ARM64
where supported by the platform implementation and dependencies, as well
as 32-bit applications on compatible systems. See the
[Phase 3C verification results](docs/reliability-audit.md#phase-3c-assessment)
for the builds actually exercised.

Tests use GoogleTest. For a standalone shared library without test dependencies,
run the following commands from the source directory.

```sh
cmake -S . -B build/client -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DLOGWEAVER_BUILD_DAEMON=OFF -DBUILD_SHARED_LIBS=ON
cmake --build build/client --target logweaver_client
cmake --install build/client --prefix build/sdk
```

Use `-DBUILD_SHARED_LIBS=OFF` for a static archive. Point
`CMAKE_PREFIX_PATH` at the install prefix in a consuming CMake project.

```cmake
find_package(logweaver CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE logweaver::client)
```

For static linking from C, enable C++ as a project language so the linker
can include the C++ runtime. The shared library exposes the two functions
in [logger.h](include/logweaver/logger.h). The [C++ wrapper](include/logweaver/logger.hpp)
calls that same ABI.

## Review packages

Run `bash prepare_texts.sh` from the project root with Git and Python 3.9+
available. Then run `python -B scripts/check_bundles.py` (or use `python3`)
to compare all four UTF-8 bundles with the current checkout without writing files.

| Under `build/` | Contents |
| --- | --- |
| `logweaver-sources.txt` | C and C++ code, authored Cap’n Proto schemas, tests, examples, build inputs and preparation scripts |
| `logweaver-changes.txt` | Pending changes to those files |
| `logweaver-openspec.txt` | Specifications, archived changes, ADRs, project guides and design documents |
| `logweaver-openspec-changes.txt` | Pending changes to that documentation and OpenSpec tooling |

Only project `.cpp` and `.hpp` files receive the generated path comment.
Packing reads current working text, including staged, unstaged and nonignored
untracked files. It removes the UTF-8 BOM, normalizes line endings to LF and
adds a missing final newline. New and deleted paths get explicit markers.
Review the selection in [pack_sources.py](scripts/pack_sources.py) when adding
source roots, build inputs or new file types.

## Architecture decisions

See the [architecture decision index](docs/adr/README.md) for the decision
history and how it relates to OpenSpec changes. The [documentation index](docs/README.md)
links to design documents and engineering reviews.

## Licensing

LogWeaver uses separate licenses for the client and the daemon. The SPDX
identifier in each source file specifies its license.

| Scope | License |
| --- | --- |
| Client library (`logweaver::client`), public C and C++ headers, client examples and `examples/logweaver.conf` | [Apache-2.0](LICENSE-APACHE) |
| Shared implementation in `src/` outside `src/daemon/`, `src/query/` and `src/rpc/`, including serialization, ring buffers, storage, INI parsing and platform support | [Apache-2.0](LICENSE-APACHE) |
| Client and shared implementation tests, shared CMake and Conan build files, profiles and client package configuration | [Apache-2.0](LICENSE-APACHE) |
| LogWeaver Core including `logweaverd`, `src/daemon/`, collector, database backends, daemon tests and `examples/logweaverd.conf` | [GPL-3.0-only](LICENSE-GPL) |
| WeaveQL query module in `src/query/` and its tests in `tests/query/` | [GPL-3.0-only](LICENSE-GPL) |
| Native query RPC in `src/rpc/`, `tests/rpc/`, `cmake/RpcTests.cmake` and `scripts/rpc_*.py` | [GPL-3.0-only](LICENSE-GPL) |
| Repository maintenance scripts and other LogWeaver code without a more specific license | [GPL-3.0-only](LICENSE-GPL) |

The Apache-2.0 client library may be **statically or dynamically linked
into proprietary applications**. Follow the [Apache license](LICENSE-APACHE),
including its redistribution and notice requirements. The standalone client
build above uses only Apache-2.0 project sources. The internal CMake target
`logweaver_core` contains the shared implementation and is also Apache-2.0.

The daemon as a whole is licensed under GPL version 3 only. Shared files
retain their Apache-2.0 license when used by the daemon. Third-party
dependencies retain their own licenses.
