# Proposal

## Why

SQLite retains formatting in the stored DDL. Comparing it byte for byte makes a source-only edit capable of breaking reopen for an otherwise supported version 1 database.

## What Changes

Validate the state table with SQLite metadata and compare the supported table and trigger definitions by token. Keep the existing state checks and read-only reopen. Exercise original, reformatted and incompatible schemas using temporary fixtures.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `sqlite-persistence` — accept insignificant formatting differences while enforcing the version 1 singleton and insertion guard.

## Impact

Refines the implementation of ADR 0006. No new decision, version, migration, dependency, insertion or client change.
