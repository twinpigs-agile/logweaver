# ADR 0009 — Ascending severity codes

- **Date** 2026-12-31
- **Status** Accepted

## Context

The previous bytes decreased with seriousness. The author explicitly approved
changing the public codes and serialized representation during development.

## Decision

Use the public C constants throughout. Trace, debug, info, warning, error,
critical, fatal and system occupy bytes 0 through 7 respectively. C++ derives
its one-byte enum from those constants. Ordinary calls accept through fatal.
Internal diagnostics use system. Keep INFO as the entry default. Index routes
by these bytes while preserving every named destination.

Use v7 signatures at all storage levels. Reject v6 without repair or conversion.
SQLite schema 3 stores the same ascending codes with a range constraint.
The schema version distinguishes the encoding. Keep each original record CRC.

## Alternatives considered

- Reversing comparisons throughout query compilation would expose two orders.
- In-place conversion of live rings would require coordinated changes to records,
  checksums and routing under the storage mutex.

## Consequences

Recompile client applications and replace all writers together. Argument width
and status codes stay fixed but old compiled calls have different meanings.
Drain old storage with matching binaries, stop writers and archive it before
creating fresh storage and a fresh database under [ADR 0010](0010-pre-release-persistent-format-compatibility-policy.md).
No compatibility translation runs on ordinary writes.

## Related decisions and specifications

- [ADR 0003](0003-supported-memory-model.md) continues to govern capacity and widths. [ADR 0007](0007-database-local-event-ingestion-sequence.md) governs insertion order and [ADR 0008](0008-event-oriented-weaveql-query-model.md) governs query types.
- [Client](../../openspec/specs/logging-client/spec.md), [records](../../openspec/specs/event-records/spec.md), [configuration](../../openspec/specs/configuration/spec.md), [storage](../../openspec/specs/ring-storage/spec.md) and [SQLite](../../openspec/specs/sqlite-persistence/spec.md).
