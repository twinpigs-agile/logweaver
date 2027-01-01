# ADR 0022 — Persistent database identity and query continuation

- **Date** 2027-01-01
- **Status** Accepted

## Context

Two independent databases may have the same last ingestion ID, even at
the same path after replacement. The author approved identifying the
database in every reusable query origin. The reader already takes a
short snapshot to establish the insertion horizon.

## Decision

At creation generate one platform UUID in the writer transaction. Store
its 16 bytes (high then low, big endian) with the singleton watermark in
SQLite v5. Reject a missing, malformed or nil ID. Return both fields as
one DatabaseState from daemon and query interfaces. Do not repeat the ID
on rows. It survives restarts, retention and maintenance.

Bind the initial clock, offset, parameters and historical watermark to this
UUID. Reject a foreign origin with a structured database mismatch before
using any positions, including retries, navigation and increments. Trust
the validated ID for the lifetime of an open connection. Assume a stable
file while open, a single supported writer protocol and no external edits
to the ID. Replace a file only after closing connections.

## Alternatives considered

A path can be reused, a watermark can coincide, and a process nonce
would unnecessarily discard progress on every restart. Per-row UUIDs
would duplicate the same 16 bytes across the database.

## Consequences

Key future viewer caches by (database_id, ingestion_id). Recheck on
reconnect, discard old cursors, acknowledgements, results and payloads
on mismatch, then start a new query. Source identity stays (storage_id,
counter). A physical copy or restore carries the UUID. A lower watermark
signals possible rewind, but equal or higher watermarks cannot prove
continuity. Independently advancing copies need a future re-identification
or lineage policy. Invalidate stale state on known restore or fork.

## Related decisions and specifications

- Extends [pull execution](0013-pull-based-weaveql-execution.md) and
  [identifier delivery](0020-identifier-only-query-results-and-on-demand-event-retrieval.md).
- [SQLite layout](0021-sqlite-event-layout.md) and [format policy](0010-pre-release-persistent-format-compatibility-policy.md).
- [Persistence](../../openspec/specs/sqlite-persistence/spec.md) and
  [execution](../../openspec/specs/weaveql-execution/spec.md).
