# Proposal

## Why

W1 can validate a selection but cannot express it as a retrieval operation. Readers need stable historical pages and independent incremental and navigation requests.

## What Changes

Generate one parameterized SELECT from a resolved program with caller-supplied time and delivery coordinates. Add a SQLite dialect, a focused navigation analysis entry point and local functional tests. Refine arithmetic nullability.

## Capabilities

### New Capabilities

- `weaveql-sql` defines compilation, dialect behavior and delivery.

### Modified Capabilities

- `weaveql-operations` accounts for arithmetic failures.
- `weaveql-analysis` checks an additional predicate in program scope.

## Impact

ADR 0011 builds on ADRs 0007–0010. The internal query library gains a backend boundary. Keep the logger, schema, storage, parser, viewer and production execution outside this change.
