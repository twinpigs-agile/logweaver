# Design

## Context

Version 1 groups newly inserted records. See the [proposal](proposal.md) for the page boundary problem.

## Goals / Non-Goals

Keep the existing writer transaction, borrowed snapshot lifetime and metadata budget. Provide SQL primitives only. No cursor service or client changes.

## Decisions

- [ADR 0007](../../../../docs/adr/0007-database-local-event-ingestion-sequence.md) supersedes [ADR 0006](../../../../docs/adr/0006-database-local-ingestion-batch-identifiers.md). Read once after BEGIN IMMEDIATE so independent connections serialize. Use the prepared insert outcome to advance a checked local integer in constant space. A separate sequence query per event would add work.
- Resolve retries and collisions even at exhaustion under [ADR 0001](../../../../docs/adr/0001-tolerate-event-identity-collisions.md). Leave storage unlocked throughout database work and retain [ADR 0005](../../../../docs/adr/0005-standalone-daemon-diagnostic-delivery.md) reporting.
- Rebuild events with a positive CHECK and unique index. Adding a default would permit unnumbered rows or require another trigger. Validate version 1 guard and state before upgrade. Use metadata and the existing token comparator on reopen.

## Risks / Trade-offs

A full copy needs disk space and a writer slot. Back up and stop old writers first. Retention can remove rows during traversal. Keep a read transaction for a stable view.

## Migration Plan

Recheck version after acquiring ownership. Create fresh tables directly or copy validated rows with row_number ordered by the legacy ordering field and identity. Keep checkpoints untouched. Publish the row count, indexes and version 2 atomically. Any failure rolls back. Restore the backup to downgrade. Reopen version 2 with read-only validation.
