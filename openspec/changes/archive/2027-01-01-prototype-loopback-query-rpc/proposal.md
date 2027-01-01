## Why

Exercise W4.3 through an isolated native viewer connection and determine whether ordered callback delivery can coexist with short SQLite snapshots.

## What Changes

Add optional local test programs, generated schema, worker pool, fixtures and measurements. Evaluate two conditional decisions following ADRs 0020 and 0022.

## Capabilities

### New Capabilities

- `local-query-rpc`: opt-in two-party transport for synthetic data.

### Modified Capabilities

None.

## Impact

Test builds only. The SQLite progress hook uses existing test access. No client dependency, daemon listener, migration or viewer.
