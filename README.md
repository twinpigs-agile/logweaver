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
synchronization and an interactive log viewer are planned.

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
Before the first upgrade, stop **all** old writers and back up the database.
The daemon upgrades the immediately preceding unversioned layout in one
transaction. It adds the batch column, index, insertion guard and state row
in place and sets `PRAGMA user_version` to 1. Allow time and disk space for
index creation. If the upgrade fails, the prior layout remains usable.
Other layouts and inconsistent batch state cause a database error.
The daemon never reconstructs missing state from the remaining events.
Older daemons omit the new column and their inserts fail after upgrade.

### Version 1 compatibility

Reopening version 1 validates the schema in a read transaction without
trial writes. SQLite [table and column metadata](https://www.sqlite.org/pragma.html#pragma_table_xinfo)
identify the strict tables in `main`, their rowid layout, column order,
types, keys, nullability and defaults. The `database_state.id` integer
primary key aliases the rowid. The other two tables use `WITHOUT ROWID`.
Index metadata identifies the required UTC and batch indexes.

The daemon also checks the [stored definitions](https://www.sqlite.org/schematab.html)
of `database_state` and the `events_require_batch` trigger on `events`.
The two CHECK expressions require `id = 1` and `last_batch_id >= 0`.
The BEFORE INSERT trigger aborts unnumbered and nonpositive inserts.
Spacing, indentation, line breaks, keyword capitalization and SQL comments
between tokens may vary. A single final semicolon is optional. The semicolon
inside the trigger body is required. Token boundaries, operators, numbers and quoted
message text must match. Rewritten expressions, alternate identifier quoting
and reordered constraints fall outside this compatibility guarantee.

### Event persistence

The daemon inserts each validated snapshot directly into `events` and
updates its ring's checkpoint in the same transaction. A failed transaction
leaves both unchanged. On retry, a primary key conflict on
`(storage_id, counter)` triggers a comparison of the original record CRC.
A match is a silent, idempotent retry. If the incoming CRC differs,
the daemon keeps the existing event and its original ring, discards the
conflicting input and continues with later events in the same transaction.
Neither the timestamp nor the ring changes the identity. After commit,
the collector reports collisions in a bounded SYSTEM diagnostic per
affected ring, with a representative counter, both CRCs and a count.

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

Use `(storage_id, counter)` for source identity, `utc_ns` for event time and
`batch_id` for the order in which transactions added rows to **this database**.
One collection pass can commit multiple ring snapshots. Each transaction
that inserts rows assigns them one shared positive number, including any
replacement diagnostics. Other databases can assign different numbers to
the same events. The identifier has no effect on the source record or CRC.

The singleton `database_state` row with `id = 1` holds `last_batch_id`.
It starts at 0. The first insertion uses 1. Publication of the new rows,
watermark and checkpoint is atomic. Empty input, retries without new rows,
discarded collisions and checkpoint progress alone consume no number.
After rollback the next successful insertion can use the same candidate.
At 9,223,372,036,854,775,807 a new insertion fails without wrapping.

Read the watermark and the interval in the same SQLite read transaction
for a consistent view. Bind the previous boundary to `?1` and the observed
watermark to `?2`. The non-unique `events_batch_id` index supports this query.

```sql
SELECT storage_id, counter, utc_ns, batch_id, message
FROM events
WHERE batch_id > ?1 AND batch_id <= ?2
ORDER BY batch_id, storage_id, counter;
```

Historical rows upgraded from the old schema have `batch_id = 0`. Use a
lower bound of -1 to include them in an initial read. The tie breakers
above provide a stable display order within a batch. Retention can remove
some or all rows of any batch without changing surviving assignments,
the watermark or checkpoints. See [ADR 0006](docs/adr/0006-database-local-ingestion-batch-identifiers.md).

### Retention

Automatic expiration is disabled by default. Set `retention_days` to a
positive number to keep that many full UTC calendar days plus today.
For example, with `retention_days = 7` on June 10, events from June 3
00:00 UTC onward are kept. The cutoff is calculated once per UTC day.
Cleanup uses `utc_ns`, so a late arrival can expire on the same pass.

After a successful collection pass, the daemon uses the `utc_ns` index
to select up to 5,000 of the oldest eligible event keys into a reusable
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
retries with a fresh copy. Storage format v6 is unchanged.

After an actual repair, the recovering process tries to record a SYSTEM
event with the reason, affected rings, counts and counter changes. Reports
never evict survivors. The client silently drops unavailable diagnostics.
Check the returned status. A failed repair leaves recovery pending. See
[local client diagnostics](docs/adr/0004-local-client-diagnostics.md) and
[daemon destinations](#where-to-find-daemon-diagnostics).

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

## Architecture decisions

See the [architecture decision index](docs/adr/README.md) for the decision
history and how it relates to OpenSpec changes.

## Licensing

LogWeaver uses separate licenses for the client and the daemon. The SPDX
identifier in each source file specifies its license.

| Scope | License |
| --- | --- |
| Client library (`logweaver::client`), public C and C++ headers, client examples and `examples/logweaver.conf` | [Apache-2.0](LICENSE-APACHE) |
| Shared implementation in `src/` outside `src/daemon/` and `src/query/`, including serialization, ring buffers, storage, INI parsing and platform support | [Apache-2.0](LICENSE-APACHE) |
| Client and shared implementation tests, shared CMake and Conan build files, profiles and client package configuration | [Apache-2.0](LICENSE-APACHE) |
| LogWeaver Core including `logweaverd`, `src/daemon/`, collector, database backends, daemon tests and `examples/logweaverd.conf` | [GPL-3.0-only](LICENSE-GPL) |
| WeaveQL query module in `src/query/` and its tests in `tests/query/` | [GPL-3.0-only](LICENSE-GPL) |
| Repository maintenance scripts and other LogWeaver code without a more specific license | [GPL-3.0-only](LICENSE-GPL) |

The Apache-2.0 client library may be **statically or dynamically linked
into proprietary applications**. Follow the [Apache license](LICENSE-APACHE),
including its redistribution and notice requirements. The standalone client
build above uses only Apache-2.0 project sources. The internal CMake target
`logweaver_core` contains the shared implementation and is also Apache-2.0.

The daemon as a whole is licensed under GPL version 3 only. Shared files
retain their Apache-2.0 license when used by the daemon. Third-party
dependencies retain their own licenses.
