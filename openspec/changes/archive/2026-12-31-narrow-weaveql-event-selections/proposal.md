# Proposal

## Why

Selecting a PID from the first nested event can force SQLite to copy its entire attachment into an intermediate result. Large fields can then exceed a reader's value limit even when all requested values are small.

## What Changes

- Narrow nested selections and shared endpoints to the required values.
- Preserve binary predicates, ordering, limits, aliases and W3 delivery.
- Compare plans and exercise local readers with large synthetic rows.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `weaveql-sql` defines intermediate projection for selected fields and binary length.

## Impact

Only SQL generation, functional coverage and documentation change. ADRs 0008, 0011, 0012 and 0013 remain in force. No new interface, architecture, dependency or schema change.
