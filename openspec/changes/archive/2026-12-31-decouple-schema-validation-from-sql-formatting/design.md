# Design

## Context

The [proposal](proposal.md) addresses two DDL strings compared during initialize_schema. The version 1 state table has a rowid alias. Events and checkpoints use composite keys without rowids.

## Goals / Non-Goals

Keep supported databases readable across formatting edits. Reject altered constraints and trigger behavior. No SQL equivalence engine, trial writes, migration or storage changes.

## Decisions

- Preserve [ADR 0006](../../../../docs/adr/0006-database-local-ingestion-batch-identifiers.md) and [ADR 0001](../../../../docs/adr/0001-tolerate-event-identity-collisions.md). This refinement changes only validation at open.
- Extend the existing main-schema metadata checks for the strict state table and its two columns. SQLite exposes id as the INTEGER primary key with no explicit NOT NULL flag. Continue checking the required indexes and committed singleton contents.
- Look up each definition by object type, name and owning table in main.sqlite_schema. Compare tokens with the existing creation literals so checks, condition, timing and action stay aligned. Compare quoted strings exactly. Ignore ordinary comments and whitespace between tokens and fold ASCII case on bare words.
- Consume borrowed SQL within its query step in linear time and constant extra space. Reopen uses the existing read transaction, including under writer contention. No changes to the insert path.

## Risks / Trade-offs

Restrict matching to the supported token forms. Reject alternate expressions, quoting conventions and changed error literals. Use temporary databases to check the accepted and rejected cases separately from state consistency.
