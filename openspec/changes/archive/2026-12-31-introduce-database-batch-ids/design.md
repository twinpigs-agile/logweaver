# Design

## Context

Each nonempty ring snapshot already uses one SQLite writer transaction and borrowed bindings. Checkpoints may advance with no surviving insertion. See the [proposal](proposal.md).

## Goals / Non-Goals

Order atomic insertions across connections while keeping identity, CRC and expiration independent. No new client data, collector queue, subscription, query language or synchronization service.

## Decisions

- Apply [ADR 0006](../../../../docs/adr/0006-database-local-ingestion-batch-identifiers.md). Serialize the state read under BEGIN IMMEDIATE. Check the signed limit before addition. Use actual insert results to decide whether to publish one watermark update before the checkpoint. At exhaustion resolve existing keys without attempting a fresh insertion.
- Retain [ADR 0001](../../../../docs/adr/0001-tolerate-event-identity-collisions.md) even for expired checkpoint evidence. Keep all SQLite work outside storage ownership under [ADR 0005](../../../../docs/adr/0005-standalone-daemon-diagnostic-delivery.md). No client changes under [ADR 0002](../../../../docs/adr/0002-client-failure-isolation.md), [ADR 0003](../../../../docs/adr/0003-supported-memory-model.md) or [ADR 0004](../../../../docs/adr/0004-local-client-diagnostics.md).
- Use a singleton with a prepared read and update. Bind one extra integer per insert without copying borrowed payloads. Use a non-unique index for interval selection. Expiration keeps its UTC index.

## Risks / Trade-offs

An older writer omitting the new column would acquire the migration default. A BEFORE INSERT trigger rejects zero. A missing watermark cannot be reconstructed from surviving events. Reject inconsistent layouts instead of reseeding them.

## Migration Plan

Recognize an empty file or the prior unversioned layout. Add the column with zero as the historical default, create the index, trigger and initial state, then publish user_version 1 in one transaction. Validate existing version 1 without reinitializing state. Stop old writers and back up before upgrading. Rollback on failure allows reopening the previous layout.
