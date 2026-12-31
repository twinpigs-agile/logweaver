# Design

## Context

[ADR 0007](../../../../docs/adr/0007-database-local-event-ingestion-sequence.md) relies on strict indexed continuation. [ADR 0010](../../../../docs/adr/0010-pre-release-persistent-format-compatibility-policy.md) requires preserving incompatible files.

## Goals / Non-Goals

Recognize the existing schema by effective index semantics. Keep version 3 and existing creation statements. No migration or new decision is needed.

## Decisions

Use index_list for identity, uniqueness and partial status. Read all key rows from index_xinfo. Count even invalid or expression keys, ignoring only auxiliary rows. Require one named table column with BINARY collation, comparing collation names case-insensitively. Either direction permits reverse traversal. Preserve read-only validation before journal changes.

## Risks / Trade-offs

Planner choice varies with statistics, data and SQLite versions. Tests assume fresh fixtures without ANALYZE and simple single-column ranges. Verify actual rows and broad search, index and sorting indicators. Never parse query plans during open.
