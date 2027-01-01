## Context

A W4.2 baseline on short-lived SQLite reads shows repeated table visits for temporal selection and repeated upper-range scans on descending continuation.

## Goals / Non-Goals

Optimize interactive selection without changing source identity, clock or paging semantics. Distinguish independent databases. No migration, RPC, ring or client changes.

## Decisions

- [ADR 0021](../../../../docs/adr/0021-sqlite-event-layout.md) selects the covered rowid layout after comparing composite keys and narrower indexes. Keep explicit transactional assignment and indexed expiration. Collapse only the validated outer backward bounds into one range. Do not simplify the shared temporal predicates.
- [ADR 0022](../../../../docs/adr/0022-persistent-database-identity.md) uses the same creation transaction and state read for UUID and watermark. Cache only the immutable UUID per validated connection. Caller-owned origins remain independent across requests.

## Risks / Trade-offs

Coverage costs writes. Test the final Release path against isolated baselines. The connection assumes a stable backing file. Rollback leaves no partially published state. Backups retain identity and require external coordination on forks. Unsupported versions fail unchanged.
