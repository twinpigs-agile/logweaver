# Design

## Context

See the [proposal](proposal.md). Existing field slots, binding resolution and collection identities already distinguish row access and reductions.

## Goals / Non-Goals

Keep analysis independent from execution and own all typed results. Change only severity representation and pre-release compatibility beyond WeaveQL. No text or SQL compiler.

## Decisions

- [ADR 0008](../../../../docs/adr/0008-event-oriented-weaveql-query-model.md) replaces the old query shapes. Reuse scalar comparison rules for chain edges with one alignment check across all operands. Keep the typed main tree immutable and alias its independent bounds so a mixed chain needs no duplicated evaluation nodes. Classify resolved bindings once in dependency order.
- [ADR 0009](../../../../docs/adr/0009-ascending-severity-codes.md) makes physical order match severity. Share constant names with routing. Change signatures, preserving widths and constant-time direct lookup without extra allocation under lock.
- [ADR 0010](../../../../docs/adr/0010-pre-release-persistent-format-compatibility-policy.md) replaces the migration provision of [ADR 0007](../../../../docs/adr/0007-database-local-event-ingestion-sequence.md). Retain individual ingestion order and original CRC evidence under [ADR 0001](../../../../docs/adr/0001-tolerate-event-identity-collisions.md). Validate SQLite before enabling WAL. Only an empty unversioned database needs initialization. Recheck under BEGIN IMMEDIATE and create schema 3 atomically with an explicit severity range. Current reopen uses a read transaction.

## Risks / Trade-offs

Argument width cannot identify old clients. Recompile them. Reject earlier versions intact before any conversion or repair. Keep interrupted-write recovery for the current storage version. Historical files require matching binaries.

## Deployment

Stop writers, archive old files and use fresh paths. No automatic migration takes place. Backward compatibility and migration become requirements with the first stable public release.
