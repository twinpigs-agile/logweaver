# ADR 0021 — SQLite event layout and query indexes

- **Date** 2027-01-01
- **Status** Accepted
- **Supersedes** [ADR 0007](0007-database-local-event-ingestion-sequence.md) in part, for the separate ingestion index only.
- **Supersedes** [ADR 0019](0019-preservation-of-original-event-utc-offsets.md) in part, for the SQLite version only.

## Context

W4.2 selects ingestion IDs before fetching rows. In the composite-key
table the ordered secondary index lacked time and severity. Checking
those columns repeatedly visited wide records. The author delegated the
choice to local Release measurements with WAL and FULL synchronization.

## Decision

Adopt configuration E in v5. Use a STRICT rowid table with explicitly
assigned positive ingestion_id INTEGER PRIMARY KEY, a unique BINARY
events_identity(storage_id, counter), events_utc_ns(utc_ns) and
events_cover(ingestion_id, utc_ns, severity). Preserve the checkpoint
table and transactional allocator. The daemon always supplies the key.
Do not use automatic assignment, AUTOINCREMENT or MAX. Restrict writes
to the supported protocol. SQLite itself can fill an omitted rowid.

For cleanup take up to 5000 ingestion IDs from the UTC index and remove
them by integer key in the same transaction. For backward history seek
to the tighter outer endpoint. Keep full visibility for nested sources.
Do not force planner choices for selection.

## Alternatives considered

With 100k mixed events the covered rowid table took about 21 ms for
broad selection versus 33 ms without coverage and over 700 ms in a
preliminary v4 run. Covering the old layout helped selection but retained
expensive payload lookups and large secondary trees. Time-first keys
can help narrow intervals but still need sorting for delivery. Leading
host or severity keys favor specific filters over general navigation.

## Consequences

One more tree than the minimal rowid layout costs writes and space.
The UTC index already carries the integer key. Payload lookup has a
direct path. Measurements assume local synthetic workloads, with no
promise that every SQLite planner or distribution selects the same
index. Schema 4 files require matching binaries. No migration.

## Related decisions and specifications

- Partially supersedes the separate ingestion index in [ADR 0007](0007-database-local-event-ingestion-sequence.md)
  and v4 designation in [ADR 0019](0019-preservation-of-original-event-utc-offsets.md).
  Assignment, offsets and local storage v8 are unchanged.
- [Format policy](0010-pre-release-persistent-format-compatibility-policy.md),
  [identifier delivery](0020-identifier-only-query-results-and-on-demand-event-retrieval.md)
  and [database identity](0022-persistent-database-identity.md).
- [Persistence](../../openspec/specs/sqlite-persistence/spec.md),
  [retention](../../openspec/specs/event-retention/spec.md),
  [SQL](../../openspec/specs/weaveql-sql/spec.md) and
  [measurements](../sqlite-performance.md).
