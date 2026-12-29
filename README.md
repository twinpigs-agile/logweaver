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
  Keep each buffer readable until the call returns. C callers can pass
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

## Collection settings

Place [logweaverd.conf](examples/logweaverd.conf) next to `logweaver.conf`.
The daemon reads it at startup. A missing file or omitted settings use
the following defaults.

```ini
[database]
driver = sqlite
directory = database
max_open_databases = 16
max_idle_events = 1000

[collector]
interval_ms = 1000
```

Relative directories resolve under the LogWeaver data directory. Absolute
paths are also supported. The daemon creates the database directory on
demand. Use a positive daily file limit, a nonnegative idle event limit
and a collection interval from 1 to 2147483647 milliseconds. Unsupported
drivers, duplicate or unknown settings and invalid values prevent startup.

The first pass runs immediately. After each pass or database failure the
daemon waits for the configured interval. A database outage does not
prevent startup. SQLite waits up to 100 ms for short-lived locks.
The daemon reports the first failure, reopens SQLite
and reloads the committed checkpoints on retry. It reports recovery once
after a complete pass succeeds. During a prolonged outage the rings can
evict unread records.

Shutdown interrupts the wait and lets a running pass finish. No final
pass is started. The next launch collects surviving records including
the previous shutdown diagnostic.

## SQLite event storage

The internal [SQLiteDatabase](src/daemon/sqlitedatabase.hpp) accepts a
directory and optional `SQLiteSettings`. It keeps up to 16 daily connections
by default, closing the least recently used first. A file also closes after
more than 1000 other events without a use. Set `max_open_databases` and
`max_idle_events` to change these limits. The metadata connection is separate.

Each event goes to the UTC date of `time_base + monotonic_ns`, in nanoseconds
since the Unix epoch. The `events` table in each `YYYY-MM-DD.db` has a primary
key on `(storage_id, counter)` and an index on `utc_ns`. The `ring` column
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
time and file date. Every row carries the original record's `record_crc`,
including replacement diagnostics. These numeric conversion diagnostics stay
in SQLite. Use a fresh database directory for this schema.

Ordinary inserts go directly to the daily file. A local primary key conflict
causes a CRC comparison. A match makes the retry idempotent. A mismatch stops
synchronization. This also applies to replacement diagnostics with valid
event times. Successful inserts require no identity lookup or registration.

Only diagnostics with invalid event times use `reception_routed` in
`metadata.db`. The diagnostic and its identity and original CRC commit
together. A retry after midnight checks the saved CRC before skipping a
duplicate.

Each cached partition connection attaches `metadata.db` once. The backend
keeps the minimum and maximum counters of the open transaction in memory.
One UPSERT per partition commit extends the range in `partition_catalog`.
This includes late arrivals and commits during LRU or idle eviction.
Keep the database files together.
SQLite uses disk rollback journals and full synchronization for atomic
commits across attached files. Once all partition transactions have committed,
the backend publishes the counter and CRC together in `checkpoints` for
the storage UUID and ring.

The catalog key is `(storage_id, partition_id)`. The partition ID is its
start time in UTC Unix nanoseconds. Each row stores the inclusive
`time_from` and exclusive `time_to` explicitly, independent of partition
duration. The current files span UTC calendar days. The final partition
includes `INT64_MAX` and uses SQL `NULL` for the unrepresentable upper
bound. The membership test is
`time_from <= t AND (time_to IS NULL OR t < time_to)`.

The singleton `catalog_state` tracks the row count and a checksum of the
time and counter ranges. A normal open checks
only metadata. A missing or inconsistent catalog triggers a transactional
rebuild from the partition files. An empty or unreadable file aborts the
rebuild. Call `SQLiteDatabase::rebuild_catalog()` after restoring or moving files
outside the backend. A valid catalog cannot detect an out-of-band file
change by itself. Rebuilding ranges does not recreate lost checkpoints or
reception claims. Back up and restore `metadata.db` with the partition files.

**Cross-partition limitation.** The event primary keys enforce uniqueness within
one file. If the same UUID and counter are reused with a changed timestamp
that selects another day, an ordinary insert can succeed in both files.
This also applies when an identity switches between event-time and
reception-time routing. There is no global index of all events. Recovery
checks every catalog range covering a suspect counter for that storage.
An exact lookup in each candidate file handles overlapping ranges and
counter gaps. Differing CRCs stop synchronization. Unrelated historical
collisions can remain undetected.

At startup and reconnection, the collector checks surviving checkpoint
records and reads the highest persisted counter from the catalog alone,
including partial commits. Unread records within the persisted counter range are
checked for possible partial commits before collection resumes.
The collector raises a rolled-back global counter under the storage
lock. Conflicting identities or unverified history below a checkpoint stop
synchronization with a diagnostic. The collector checks snapshots outside
the lock and immediately validates and repairs the live mapping on corruption,
then retries once with a fresh copy. Storage format v6 is unchanged.

After a repair, the recovering process writes a SYSTEM record with the reason,
affected rings, counts and counter changes. If reporting would evict a live
record, the diagnostic goes to standard error. Failed repairs also report to
standard error and leave recovery pending.

## Build and install the client

The client requires a C++20 compiler and native platform libraries. Tests
use GoogleTest. For a standalone shared library without test dependencies,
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

## Licensing

LogWeaver uses separate licenses for the client and the daemon. The SPDX
identifier in each source file specifies its license.

| Scope | License |
| --- | --- |
| Client library (`logweaver::client`), public C and C++ headers, client examples and `examples/logweaver.conf` | [Apache-2.0](LICENSE-APACHE) |
| Shared implementation in `src/` outside `src/daemon/`, including serialization, ring buffers, storage, INI parsing and platform support | [Apache-2.0](LICENSE-APACHE) |
| Client and shared implementation tests, shared CMake and Conan build files, profiles and client package configuration | [Apache-2.0](LICENSE-APACHE) |
| LogWeaver Core including `logweaverd`, `src/daemon/`, collector, database backends, daemon tests and `examples/logweaverd.conf` | [GPL-3.0-only](LICENSE-GPL) |
| Repository maintenance scripts and other LogWeaver code without a more specific license | [GPL-3.0-only](LICENSE-GPL) |

The Apache-2.0 client library may be **statically or dynamically linked
into proprietary applications**. Follow the [Apache license](LICENSE-APACHE),
including its redistribution and notice requirements. The standalone client
build above uses only Apache-2.0 project sources. The internal CMake target
`logweaver_core` contains the shared implementation and is also Apache-2.0.

The daemon as a whole is licensed under GPL version 3 only. Shared files
retain their Apache-2.0 license when used by the daemon. Third-party
dependencies retain their own licenses.
