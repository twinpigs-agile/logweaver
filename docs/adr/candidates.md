# Candidates for retrospective architecture decisions

These notes describe observable choices in LogWeaver. They do not establish
approval, historical intent, decision dates or rejected alternatives. The
questions are for the project author. Use the [ADR lifecycle](README.md)
if a choice warrants a record after review.

## Client and storage

### Separate event recording from collection and persistence

Applications write to local mapped rings. The daemon reads snapshots and
owns database work. The client can record while the daemon is unavailable,
subject to eviction.

- Evidence — [client](../../src/logger.cpp), [daemon application](../../src/daemon/application.cpp), [build targets](../../CMakeLists.txt).
- Specifications — [logging client](../../openspec/specs/logging-client/spec.md), [event collection](../../openspec/specs/event-collection/spec.md).
- Author question — Which dependency and availability guarantees must every client distribution preserve?

### Expose a C ABI with a thin C++ wrapper and a process-lifetime client

Both APIs use the same initialization and write boundary. Initialization is
retryable until success. The client then retains its mapping through static
destruction. POSIX prefork support refreshes the child PID.

- Evidence — [C ABI](../../include/logweaver/logger.h), [C++ wrapper](../../include/logweaver/logger.hpp), [singleton](../../src/logger.cpp), [process metadata](../../src/platform/process.cpp).
- Specifications — [logging client](../../openspec/specs/logging-client/spec.md).
- Author question — What ABI compatibility period and library loading assumptions should the project promise to downstream applications?

### Bind partitioning and severity routing to the storage identity

Creation establishes ring sizes and a many-to-one severity mapping. Default
reopen uses the persisted configuration even if the external INI changes.
Each event keeps its own severity.

- Evidence — [creation and reopen](../../src/storage/storage.cpp), [storage settings](../../src/storage/config.cpp), [routing](../../src/ringbuffer/ringbuffers.cpp).
- Specifications — [configuration](../../openspec/specs/configuration/spec.md), [storage lifecycle](../../openspec/specs/storage-lifecycle/spec.md), [event insertion](../../openspec/specs/event-insertion/spec.md).
- Author question — What identity and compatibility rules should govern a deliberate change to an existing partition or route?

### Order independent rings by one storage-wide counter

Writes reserve a common counter across rings with independent histories
and eviction. Each reader traverses one history. Timestamps can decrease.
Local validation checks counter order within each ring, while persistence
uses the storage UUID and counter as the event key.

- Evidence — [counter allocation and validation](../../src/ringbuffer/ringbuffers.cpp), [navigation](../../src/ringbuffer/ringiterator.cpp), [database keys](../../src/daemon/sqlitedatabase.cpp).
- Specifications — [ring storage](../../openspec/specs/ring-storage/spec.md), [ring reading](../../openspec/specs/ring-reading/spec.md), [SQLite persistence](../../openspec/specs/sqlite-persistence/spec.md).
- Author question — Where should responsibility for detecting cross-ring identity collisions end when the corresponding database row no longer exists?

### Encode v6 events with relative links and independently verifiable payloads

Frames use a fixed little-endian header and counted variable fields. Link
distances include holes and wrap padding. Their complements can be checked
independently of the CRC covering the counter, metadata and payload.

- Evidence — [header layout](../../src/ringbuffer/record.hpp), [serialization](../../src/ringbuffer/record.cpp), [link construction](../../src/ringbuffer/ringbuffer.cpp).
- Specifications — [event records](../../openspec/specs/event-records/spec.md), [ring storage](../../openspec/specs/ring-storage/spec.md).
- Author question — Which on-disk invariants must remain readable across releases and when is a format break acceptable?

### Recover redundant metadata and rebuild each ring independently

Metadata replicas sit at opposite ends of the storage and ring areas.
Recovery checks the original identity and partition, retains available
watermarks and can reconstruct links from surviving frames. Storage attempts
a diagnostic without evicting survivors.

- Evidence — [v6 metadata](../../src/ringbuffer/storageformat.hpp), [physical scan](../../src/ringbuffer/ringbuffer.cpp), [collection repair](../../src/ringbuffer/ringbuffers.cpp), [recovery reporting](../../src/storage/storage.cpp).
- Specifications — [storage recovery](../../openspec/specs/storage-recovery/spec.md), [ring storage](../../openspec/specs/ring-storage/spec.md).
- Author question — How should recovery treat a valid-looking embedded frame inside a damaged outer record when its original role cannot be established?

### Coordinate access with one recoverable lock per storage

Participants share a companion lock file and native synchronization within
one kernel. Abandoned acquisition transfers exclusive ownership and a recovery
obligation. Unfinished recovery passes that obligation to the next owner.

- Evidence — [guard contract](../../src/platform/namedmutex.hpp), [Linux](../../src/platform/namedmutex_linux.cpp), [Windows](../../src/platform/namedmutex_windows.cpp), [macOS](../../src/platform/namedmutex_macos.cpp).
- Specifications — [storage synchronization](../../openspec/specs/storage-synchronization/spec.md), [storage lifecycle](../../openspec/specs/storage-lifecycle/spec.md).
- Author question — Which cross-account, container and thread-termination cases are required deployment guarantees on each platform?

### Separate live access, packed copies and physical snapshots

Live views borrow protected bytes. Packed copies omit gaps. Snapshot acquisition
chooses physical bounds without traversing records, preserves intervening
bytes and defers the backward completeness proof and CRC checks until after
unlocking. Consumers own the buffer and cursor.

- Evidence — [reader contract](../../src/ringbuffer/ringbuffers.hpp), [packed copy](../../src/ringbuffer/ringiterator.cpp), [snapshot validation](../../src/ringbuffer/ringsnapshot.cpp).
- Specifications — [ring reading](../../openspec/specs/ring-reading/spec.md), [record batches](../../openspec/specs/record-batches/spec.md), [ring snapshots](../../openspec/specs/ring-snapshots/spec.md).
- Author question — Which bounds on lock-held work, memory use and detection of overwritten history are essential for future consumers?

## Daemon and database

### Run collection and maintenance synchronously under a native host

One daemon runs per storage. Its application thread collects by increasing
ring capacity with one reusable snapshot buffer, then runs bounded maintenance.
Native hosts handle readiness, instance control and shutdown.

- Evidence — [application loop](../../src/daemon/application.cpp), [collector](../../src/daemon/collector.cpp), [POSIX host](../../src/daemon/host_posix.cpp), [Windows host](../../src/daemon/host_windows.cpp).
- Specifications — [daemon hosting](../../openspec/specs/daemon-hosting/spec.md), [event collection](../../openspec/specs/event-collection/spec.md).
- Author question — Which ordering, memory and shutdown constraints must be retained if collection latency increases?

### Commit events and per-ring checkpoints atomically in SQLite

A single WAL database stores the snapshot events and their checkpoint in
one transaction. A conflicting identity triggers comparison of original
record CRCs. Numeric replacement diagnostics retain the original identity
and checksum.

- Evidence — [database contract](../../src/daemon/database.hpp), [SQLite transactions](../../src/daemon/sqlitedatabase.cpp).
- Specifications — [SQLite persistence](../../openspec/specs/sqlite-persistence/spec.md), [event collection](../../openspec/specs/event-collection/spec.md).
- Author question — Which transaction, retry and diagnostic guarantees are required of every backend, and which are specific to SQLite?

### Preserve durable counter progress across expiration and restart

Retention incrementally deletes events by UTC time and keeps checkpoints.
On connection, the collector uses surviving events and all checkpoints for
the storage UUID to check and, if necessary, raise its global watermark.
Ordinary writers do not consult the database.

- Evidence — [retention queries](../../src/daemon/sqliteretention.hpp), [durable floor](../../src/daemon/sqlitedatabase.cpp), [reconciliation](../../src/daemon/collector.cpp).
- Specifications — [event retention](../../openspec/specs/event-retention/spec.md), [event collection](../../openspec/specs/event-collection/spec.md).
- Author question — What coordination is required before allowing writers to resume after an older storage file is restored?

### Distinguish database outages from unresolved consistency failures

The application reconnects after transient database failures and reloads
checkpoints. Snapshot corruption prompts immediate live verification.
Detected conflicting CRCs stop synchronization and trigger reporting.

- Evidence — [failure categories](../../src/daemon/database.hpp), [collector recovery](../../src/daemon/collector.cpp), [outage handling](../../src/daemon/application.cpp).
- Specifications — [daemon hosting](../../openspec/specs/daemon-hosting/spec.md), [event collection](../../openspec/specs/event-collection/spec.md), [storage recovery](../../openspec/specs/storage-recovery/spec.md).
- Author question — Should a stop caused by an unresolved identity collision persist across daemon restarts, and how is resolution confirmed?

## WeaveQL

These historical notes predate the accepted [event model](0008-event-oriented-weaveql-query-model.md).

### Separate query construction, semantic analysis and execution inputs

The IR represents expressions and queries by value with shared recursive
targets. The analyzer builds an independent typed representation. Time scope
and the NOW sample belong to a separate context. The module performs no
database execution.

- Evidence — [IR](../../src/query/ir.hpp), [context](../../src/query/context.hpp), [analysis output](../../src/query/semantic.hpp), [resolution](../../src/query/semantic.cpp).
- Specifications — [WeaveQL IR](../../openspec/specs/weaveql-ir/spec.md), [semantic analysis](../../openspec/specs/weaveql-analysis/spec.md).
- Author question — Which boundaries between construction, static analysis and time scope should remain invariant as additional query stages are introduced?

### Track collection identity and nullability in structural query types

The event schema is an ordered record. Lists and collections are distinct.
Aligned projections retain source identity for element-wise operations.
The analyzer distinguishes group aggregates from explicit reductions and
tracks nullability at each type level.

- Evidence — [types](../../src/query/types.hpp), [operation typing](../../src/query/operations.cpp), [scopes](../../src/query/semantic.cpp).
- Specifications — [result types](../../openspec/specs/weaveql-types/spec.md), [operations](../../openspec/specs/weaveql-operations/spec.md), [query scopes](../../openspec/specs/weaveql-queries/spec.md).
- Author question — Is sharing one subquery object intended to define alignment permanently, or is it only the current way to represent a common source?
