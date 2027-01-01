# Shared local storage

`Storage(path, sizes)` opens or creates a v8 file. Sizes include both ring
headers. `Storage(path)` only opens an existing file. Opening always validates
the collection and attempts recovery if needed. A missing or conflicting UUID
prevents access. A changed OS boot ID updates the clock generation and clears
the prior correction without rewriting records.

```cpp
#include "storage.hpp"
#include <array>

void append(const std::filesystem::path& path)
{
    using namespace logweaver::impl;
    constexpr std::array<std::uint64_t, 2> sizes{65536, 16384};
    constexpr SeverityMapping mapping{1, 1, 1, 0, 0, 0, 0, 0};
    Storage storage(path, sizes, mapping);
    auto access = storage.lock();
    const auto result = access->write({.severity = Severity::info, .message = "ready"});
    if (!result) {
        access.require_recovery();
        throw StorageError(result.error);
    }
}
```

The eight ring indices correspond to `trace`, `debug`, `info`, `warning`,
`error`, `critical`, `fatal` and `system` in that order. Each must be less than the
ring count. The example sends info, debug and trace to ring 1. Omitting the
mapping routes every level to ring 0 on creation and reads the stored mapping
on reopen. An explicit mapping must match the existing one.

Entries default to `info`. Routed `write(entry)` rejects `system`, which is
reserved for LogWeaver diagnostics via `write_system(entry)`. Low-level
`write(index, entry)` bypasses routing. Each record retains its own level,
available through `record.severity()` even when several levels share a ring.

Keep the storage instance alive for the whole scope of the guard. Never
reacquire the same mutex on that thread. Readers, iterators and record views
borrow mapped bytes and must stay inside the guard. For longer processing,
use `copy_after` or `snapshot_after` under the guard and process the copy afterwards.
Do not reinitialize a live collection through the guard.

## Local windows and borrowed views

The [memory model](../../docs/adr/0003-supported-memory-model.md) applies to
both 32-bit and 64-bit applications. For n rings, count both copies of the
fixed headers and n descriptors, one 44-byte [offset schedule](../../docs/source-offsets.md)
and the sum of all configured ring sizes. The schedule follows the leading
metadata, before its descriptors. A 103-byte record has its source offset
at byte 101. Minimum ring size is 223 bytes.
Any slack also counts toward the mapped extent. The full contiguous window
must fit the v8 unsigned 64-bit size, SIZE_MAX, PTRDIFF_MAX, INT64_MAX and
the native file length (POSIX off_t or Windows signed 64-bit). Conventional
32-bit applications have a ceiling of 2,147,483,647 bytes. Actual allocation
or mapping can fail sooner. An excessive configuration fails before creation.
An oversized existing file fails inspection before mapping or repair, with
no data change. Native file inspection errors can surface as platform errors.

Public callers keep all text and binary ranges readable and stable through
return. Internally, every LogEntry field must stay independent of bytes that
the call can change. Supply each independent byte window used for pointer
differences as one live array of at most PTRDIFF_MAX bytes. Keep source
and destination ranges disjoint for non-overlapping copies.

- A physical position includes a borrowed record and belongs to one ring.
  Keep the record, its field bytes and placement unchanged through use.
  Ring changes invalidate live iterators and records. A reader requires
  its original accessible mapping and synchronized access.
  A fast count or endpoint describes only the selected completed state.
  It cannot certify the other slot, the entire chain or its payloads.
  Use full validation for those checks.
- ReadCursor stores values only. Scope them to one storage UUID and ring.
  The offset is a hint. Acquisition never decodes a record through that hint.
- Both copy destinations must be writable and independent of **all** source
  storage, including collection metadata, other rings and slack. The fast
  overlap checks see only the source ring. A snapshot owns its captured
  metadata and borrows the copied interval. A RecordBatch borrows exactly
  the packed prefix. Either can be validated and iterated after the source
  is gone. Keep the corresponding output alive and unchanged through all
  derived iterators, records and fields.
- Supply stable original repair settings and separate writable detail slots
  for the call. Keep scratch space independent of data to preserve. Storage
  uses separate vectors for sizes and results. The collector owns its copy
  buffer. Header encoding uses local arrays.

Version 8 retains ascending severity bytes and adds signed source minutes. A version 7 file is rejected without
repair. Drain it with the matching release, stop writers and archive it before
creating a fresh file. Do not relabel the file. Original checksums cover severity.

## Record links in v8

`RingState::first`, `RingState::last` and `ReadCursor::offset` are absolute byte
offsets from the start of the ring's data area. A record's `next()` and its
successor's `prev()` store the same distance between record starts, including
holes and unused bytes at wraparound. A single record has two zero links.
In a larger ring the forward distances, including the closing link, sum to
the data capacity.

To traverse a linear copy of a chronological interval, keep every byte from
the first record start through the last record end, joining the two spans
at wraparound. Add `next()` or subtract `prev()` from the local record start.
Stop at the interval endpoints and check each step against the copy bounds.
The links need no adjustment. The `copy_after` method packs the records
without gaps. Use `RecordBatch` for those bytes.

## Incremental reads

Keep a separate `ReadCursor` per consumer, storage UUID and ring. Start with
`ReadCursor{}`. Both iterator directions expose `offset()` and `cursor()`.
An offset is relative to the ring's record area and can be zero. A cursor
contains no pointers, so it can outlive a lock, a writer update or a repair.
Use `ReadCursor{counter}` when only the counter was saved.

```cpp
#include "storage.hpp"

logweaver::impl::CopyResult read_page(
    logweaver::impl::Storage& storage, std::size_t index,
    logweaver::impl::ReadCursor cursor, std::span<std::byte> output,
    std::size_t max_records)
{
    auto access = storage.lock();
    const auto reader = access->buffer(index);
    if (!reader)
        return {.error = logweaver::impl::RingError::invalid_index, .cursor = cursor};
    return reader->copy_after(cursor, output, max_records);
}
```

Use `RecordBatch{output.first(result.bytes)}` after releasing the lock.
Advance to `result.cursor` once the consumer accepts the complete copied
prefix. An empty result leaves the cursor unchanged. A zero record limit
only probes for more data. A positive limit with insufficient room for the
first record reports `buffer_too_small`. In that case `required_bytes` is the
full serialized size of that record, including its header. Otherwise it is
zero. Grow the destination outside the storage lock and retry with the
unchanged cursor. Intervening writes can evict that record, so check the new
result again. A structural error can leave a readable prefix. Payload CRC
verification belongs to the batch consumer.

`reader.after(cursor)` borrows the ring and requires the lock throughout
iteration. The counter is an exclusive lower bound even after eviction.
A valid saved position allows constant-time resumption. A stale position
falls back to counter search. `reader.unread_count(cursor)` counts surviving
records, excluding gaps. It returns an empty optional on a failed search.
Counting may walk the ring because record headers contain no ordinal.

## Physical snapshots

Use `snapshot_after` to keep the locked work independent of the record count.
Acquisition reads the ring state and, when needed, the last record header.
It copies the physical interval in one or two operations, preserving holes,
wrap padding and links. The hint selects the start of the copy, inclusive.
It is never used to look up a record. Unsuitable hints select the full live
interval. Keep the destination separate from storage and leave the copied
bytes unchanged while using the snapshot, its iterators or its records.

```cpp
#include "storage.hpp"

logweaver::impl::SnapshotResult read_snapshot(
    logweaver::impl::Storage& storage, std::size_t index,
    logweaver::impl::ReadCursor committed, std::span<std::byte> output)
{
    using namespace logweaver::impl;
    const auto acquire = [&](ReadCursor hint) -> SnapshotResult {
        auto access = storage.lock();
        const auto reader = access->buffer(index);
        if (!reader)
            return {.error = RingError::invalid_index};
        return reader->snapshot_after(hint, output);
    };

    auto result = acquire(committed);
    if (result)
        result.error = result.snapshot.validate();
    if (result.error == RingError::full_snapshot_required) {
        result = acquire({committed.counter, invalid_offset});
        if (result)
            result.error = result.snapshot.validate();
    }
    return result;
}
```

On `buffer_too_small`, the destination is untouched. Grow it outside the
lock to at least `required_bytes` and retry. The required size can change
between acquisitions. The ring data capacity always suffices.

Validation walks backward from the copied tail through the first record
at or below the committed counter or the actual ring head. It checks CRCs,
framing, counter order and links on that path. An insufficient prefix can
require a full copy. Corruption is reported separately. A full copy never
requests another full copy. The ring watermark can exceed the surviving
tail counter after recovery, so only the validated tail can advance a cursor.

After successful validation, iterate `result.snapshot` or
`result.snapshot.newest_first()` for the unread records. Save
`result.snapshot.cursor()` only after accepting all of them. Before validation,
on failure or with no unread records, the range is empty and the snapshot
retains the cursor supplied to that acquisition.

## Opening the default storage

`Storage::open_default()` opens `events.lw` in the selected data directory.
When the file is missing, the process holding the storage mutex reads
`logweaver.conf` from the configuration directory and creates the storage.
If the configuration file is absent, the example's six rings are used.
They contain 1, 4, 8, 16, 32 and 64 MiB respectively. System diagnostics
have their own ring. Fatal and critical share ring 1, error uses ring 2,
warning uses ring 3, info uses ring 4, and debug and trace share ring 5.
An invalid or unreadable file stops creation. No INI file is generated.

Once published, the storage owns its partition and routing. Opening or
repairing it through `open_default()` does not read the INI file, even if
the file has changed. To recover after losing both configuration replicas,
use the explicit constructor with the original settings.

- `Storage::open_existing()` opens the default file only if it already exists.
- `Storage::open_default(sizes, mapping)` uses explicit settings at the
  default location and checks them against existing storage.
- `Storage(path)` and `Storage(path, sizes, mapping)` use the supplied path
  directly. Neither reads the INI file.

## Configuration syntax

See the [example logweaver.conf](../../examples/logweaver.conf). The two
sections may appear in either order. Both are required exactly once.

- In `[buffers]`, assign a size to each consecutive index starting at 0.
  Entries may be listed out of order. Unsuffixed sizes are decimal bytes.
  Uppercase `K`, `M` and `G` mean 1024, 1024² and 1024³ bytes respectively.
  Each size includes the ring headers and must fit at least one empty record.
- In `[routing]`, assign each of the eight lowercase severity names exactly
  once to a defined buffer index. Several names may share an index.
- Use `key = value` with optional spaces or tabs around the equals sign.
  Blank lines and comments starting with `#` or `;` are allowed. The parser
  accepts LF, CRLF and an optional UTF-8 BOM.
- Duplicate entries, unknown names, missing routes, invalid numbers and
  arithmetic overflow cause `std::invalid_argument`.

## File locations

`platform::resolve_paths()` returns `config_dir` and `data_dir`. The resolver
in `src/platform/paths.hpp` selects the directories in this order.

1. A nonempty `LOGWEAVER_HOME` supplies both directories directly. Use an
   absolute path for consistent results across working directories.
2. With `LOGWEAVER_PORTABLE=1`, both directories are `logweaver/` beside
   the running executable. The working directory, library location and
   build type have no effect. Only the exact value `1` enables this mode.
3. Otherwise the following machine-wide defaults apply.

| System | Configuration | Data |
| --- | --- | --- |
| Windows | Common application data (ProgramData)\LogWeaver | Same |
| Linux | `/etc/logweaver` | `/var/lib/logweaver` |
| macOS | `/Library/Application Support/LogWeaver` | Same |

The resolver creates the selected home or portable directory if missing.
An error creating it stops the operation. The explicit `Storage(path, sizes)`
constructor always uses the supplied path.

## Deployment

V8 stores fixed-width fields, including 64-bit offsets and counters, on
both application widths. Every participant needs a representable file and
compatible synchronization. Windows uses a common file-derived mutex name
and LONG marker. Linux embeds a native pthread mutex, so different ABIs
cannot be assumed to interoperate even for small files. macOS uses its
own file lock and marker protocol. Separate builds passing tests do not
establish simultaneous mixed-width coordination.

- Share the **directory** containing the data file and its `.lw-lock` file.
  Mounting only the data file into containers creates separate lock domains.
  Use a local filesystem with coherent shared mappings on one kernel.
  Do not mix different hosts, VMs or operating systems on the same live file.
- Give the participating accounts read/write access to both files. Configure
  the parent directory's inherited ACLs or POSIX group, default ACL and umask
  for new files. Creation also needs permission to publish a file in that
  directory. Protect the directory from replacement by untrusted accounts.
- Use one stable filename. Hard links are rejected. Never remove, truncate,
  resize or replace either live file. The lock file is native coordination
  state and is separate from the portable v8 bytes.
- On Linux the volume must support open-file-description locks and shared
  futexes. All clients need a compatible pthread ABI and a consistent boot ID.
  A shared `/dev/shm` or identical absolute mount path is unnecessary.
- Windows clients including services must share the Global kernel object
  namespace. Isolated Windows container silos cannot coordinate across
  separate namespaces. The mutex key uses the companion file's volume and ID.
- macOS uses independent file locks, a mapped recovery marker and a pthread
  exit hook. Process exit releases the file lock. Forced Mach thread termination
  that bypasses pthread cleanup while the process lives is unsupported.

## Interrupted operations

After a repair the client attempts a non-evicting SYSTEM report under
existing ownership. Optional detail allocation, formatting, process lookup
or local insertion can fail. Use available totals or a short message when
possible, otherwise drop the report without reserving a counter or retrying.
No client path writes to external streams. A repair failure propagates
unchanged. See [ADR 0004](../../docs/adr/0004-local-client-diagnostics.md).

The daemon supplies an independent result for each open, verification or
acquisition. At most one repair runs in that scope. Storage copies an
unavailable report or records the failure codes and number of rings checked.
The daemon creates the pending result before acquiring the guard. The guard
releases first, even if construction fails. Only then can the daemon call
the [selected destination](../../README.md#where-to-find-daemon-diagnostics).
Repeated failures on that storage instance stay silent until successful
validation or repair.

A separate enclosing collector or lifecycle message follows any pending
recovery report. There is no queue. The recovery copy and bounded daemon
messages each hold up to 1,023 bytes plus a terminator. On overflow the
writer keeps a complete UTF-8 prefix of at most 1,020 bytes and appends
`...`. A fallback label counts toward the formatted message limit.
Delivery failure ends the attempt without acquiring storage again.
See [ADR 0005](../../docs/adr/0005-standalone-daemon-diagnostic-delivery.md).

The next owner validates and repairs before granting access after abandonment
or an explicit `require_recovery()`. If recovery throws, the obligation passes
to the next owner. Supply the original sizes when opening a file that needs
both configuration tables rebuilt. If both mapping copies are lost, also
supply the original mapping for a non-default configuration. Recovery checks
the reconstructed configuration against the stored fingerprint.

An open with mismatched sizes or mapping rejects the caller's configuration without
marking a healthy file for recovery.

Creation publishes a completed file by a no-replace rename. Each open holds
the storage mutex while cleaning up orphaned staging files. Reserve the name
`<filename>.lw-init-<high>-<low>` for staging, with the two UUIDv4 halves
in decimal. Cleanup skips links, directories, files with their own
`.lw-lock` companion and files whose published UUID differs from the name.
Files that cannot be removed are retried on later opens. The protocol covers
process termination and interrupted writes. It does not guarantee durability
of every record across power loss.
