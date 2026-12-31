# ADR 0010 — Pre-release persistent format compatibility policy

- **Date** 2026-12-31
- **Status** Accepted
- **Supersedes** [ADR 0007](0007-database-local-event-ingestion-sequence.md) in part, for automatic migration only.

## Context

LogWeaver has no deployed user installations requiring compatibility with
earlier development builds. The project author explicitly approved supporting
only current persistent formats until the first stable public release. Keeping
transitional schemas would require reconstructing event order and translating
severity codes with different meanings across versions.

## Decision

Keep explicit versions for persistent structures. During pre-release development,
accept only the current version of each format. Initialize new storage directly.
Reject incompatible files intact, without upgrade, downgrade, reinterpretation,
deletion or automatic replacement. Backward compatibility and migration support
become architectural requirements starting with the first stable public release.

Local storage uses v7. An unsupported version returns unsupported_version.
Ordinary validation and interrupted-write recovery apply within v7 only.

Initialize SQLite schema 3 directly in an empty database with user_version 0
and no schema objects. Check existing databases for version, current definitions,
indexes and consistent state. Reject unsupported or inconsistent databases with
a database error before making persistent changes. Preserve the individual
ingestion sequence, transactional checkpoints and persistent watermark in ADR 0007.

## Alternatives considered

- Maintaining converters for all historical layouts would require permanent
  fixtures and conversion rules for data used only during development.
- Recreating an incompatible file would discard development data and evidence.

## Consequences

Developers must stop old writers, keep historical files separately and use
fresh paths for incompatible versions. Read old files with matching binaries.
Test direct initialization, reopening, rejection without modification and
current-format recovery. Remove tests and code dedicated to old conversions.
Review version increments whenever a persisted meaning changes, even if its
width stays fixed.

## Related decisions and specifications

- [ADR 0009](0009-ascending-severity-codes.md) defines the current level codes.
- [Storage lifecycle](../../openspec/specs/storage-lifecycle/spec.md),
  [recovery](../../openspec/specs/storage-recovery/spec.md) and
  [SQLite persistence](../../openspec/specs/sqlite-persistence/spec.md).
