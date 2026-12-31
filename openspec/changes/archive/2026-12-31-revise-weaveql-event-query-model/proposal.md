# Proposal

## Why

WeaveQL readers select complete original events. A single mandatory history scope gives every collection the same temporal bounds while leaving delivery decisions to the caller.

## What Changes

- **BREAKING** Replace configurable sources, projections and grouping with a main predicate and optional filtered, sorted and limited nested selections.
- Type timestamps, durations and severity independently. Resolve named constants and preserve symbolic NOW.
- Analyze ordered chains once and extract mandatory event-independent time bounds.
- **BREAKING** Adopt ascending severity codes under ADR 0009. Recompile clients, use storage v7 and initialize SQLite schema 3 directly. Reject incompatible files unchanged under ADR 0010.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `weaveql-ir` defines event queries, constants and chains.
- `weaveql-types` describes the fixed event schema, time and severity.
- `weaveql-operations` types temporal arithmetic, comparisons and explicit reductions.
- `weaveql-analysis` resolves dependencies and extracts symbolic scope.
- `weaveql-queries` defines common history and local selection semantics.
- `logging-client`, `event-records`, `event-insertion` and `configuration` align codes and preserve named routes.
- `ring-storage`, `storage-lifecycle` and `storage-recovery` distinguish incompatible encodings.
- `sqlite-persistence` validates current definitions and persistent state, removing automatic migration.

## Impact

The internal C++ query module and its in-memory tests change under ADR 0008. ADR 0007 continues to govern physical insertion order. The approved severity and pre-release compatibility decisions also affect the client and persistence. Parsing and execution remain out of scope.
