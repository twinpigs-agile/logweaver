# Proposal

## Why

W3.2 produced different historical results for the same input on different
standard libraries. The author wants one reproducible offset for the entire
logical query, independent of regional data.

## What Changes

- Replace the internal named zone argument with signed minutes in [−1439, 1439], default zero.
- Resolve local timestamps and day cuts with exact integer arithmetic.
- Remove regional transition handling, lookups and associated errors.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `weaveql-ir` carries a numeric offset and symbolic local timestamps.
- `weaveql-operations` projects every instant with the fixed offset.
- `weaveql-execution` validates and preserves the original offset.
- `weaveql-sql` lowers fixed days and exact recurring filters.

## Impact

ADR 0015 partially supersedes ADR 0014 with explicit author approval.
Changes affect internal C++ callers, query compilation, SQLite helpers and
tests. Preserve the logging API, formats, historical documents and delivery
contracts. Viewer and parser examples describe future work.
