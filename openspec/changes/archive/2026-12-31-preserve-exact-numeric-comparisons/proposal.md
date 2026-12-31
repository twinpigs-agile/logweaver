# Proposal

## Why

An integer above 2^53 can round to its neighbor when projected as a real. Equivalent scalar, tuple and membership predicates can select different events.

## What Changes

Preserve represented numeric values through comparison, membership and selection. Perform real conversion at arithmetic operations. Record the approved cross-dialect rule in ADR 0012 and test the actual SQLite statements.

## Capabilities

### Modified Capabilities

- `weaveql-types` distinguishes common sequence types and stored values.
- `weaveql-operations` distinguishes arithmetic results and numeric comparisons.
- `weaveql-sql` preserves physical values in composites, selections and membership.

## Impact

Internal SQL generation, functional tests and documentation. No change to the event schema, storage, client or execution architecture.
