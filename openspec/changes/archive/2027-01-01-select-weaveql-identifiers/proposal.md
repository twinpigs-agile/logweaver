# Proposal

## Why

A viewer can index many matches while displaying only a few rows. Copying
every message during selection ties query cost to invisible payloads.

## What Changes

- **BREAKING** Deliver ingestion IDs from execute and replace get_event
  with ordered, all-or-error get_events. Preserve missing and duplicate positions.
- Keep attachment content separate and the logical language event-oriented.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `weaveql-ir` distinguishes logical results from delivery.
- `weaveql-sql` selects a single physical ID column.
- `weaveql-execution` separates selection limits, event retrieval and continuation.

## Impact

Internal C++ readers, SQLite queries, tests and viewer guidance change.
ADR 0020 partially supersedes delivery provisions of ADRs 0011 and 0013.
No schema, public client, logging or transport changes.
