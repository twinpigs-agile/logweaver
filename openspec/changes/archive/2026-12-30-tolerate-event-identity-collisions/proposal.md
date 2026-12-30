# Proposal

## Why

A power failure can leave valid mapped storage behind the committed database.
Writers can reuse counters before reconciliation. Stopping collection on the
first conflicting incoming event then prevents unrelated valid events from
reaching the database, even after the counter has recovered.

## What Changes

- Preserve the durable event and its original ring. Recognize identical retries
  and diagnose differing incoming CRCs without interrupting collection.
- Atomically checkpoint processed records, including discarded collisions, with
  authoritative CRCs. Respect retention and exact evidence across rings.
- Check older live records on each connection even behind a matching checkpoint.
  Aggregate diagnostics without evicting live records.
- Keep contradictory durable evidence fatal and preserve transaction failure,
  outage handling, counter recovery and storage repair behavior.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `event-collection`: reconciliation, committed progress and collision reports.
- `sqlite-persistence`: authoritative CRC selection and atomic mixed snapshots.
- `daemon-hosting`: continue through incoming collisions without outage handling.

## Impact

This changes the architectural policy on event loss and availability. There
were no earlier Accepted ADRs. Record the author's approval in ADR 0001.
Changes affect daemon database implementations, collector, tests and recovery
documentation. Reviewed storage-recovery, event-retention and ring-snapshots
retain their contracts. No schema, v6 format, client or locking changes.
