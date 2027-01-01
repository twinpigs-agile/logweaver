# Proposal

## Why

The viewer needs an owning textual query interface over the existing event
model with reusable typed inputs, accurate diagnostics and local execution.

## What Changes

Add ASCII-insensitive names, immutable parameters, a handwritten UTF-8 lexer
and parser, integer bit operations, comparison-local NOCASE, detailed errors
and executable examples. Keep one IR and SQL statement per retrieval.

## Capabilities

### New Capabilities

- `weaveql-language` defines textual programs and expression diagnostics.

### Modified Capabilities

- `weaveql-analysis` unifies name resolution.
- `weaveql-execution` retains typed parameter values.
- `weaveql-operations` defines unary plus, bit operations and text modifiers.
- `weaveql-sql` handles native case behavior and typed values.

- `configuration`, `event-records`, `ring-storage`, `storage-recovery`, `storage-lifecycle` `daemon-hosting` and `logging-client` carry offset metadata in v8.
- `sqlite-persistence`, `event-insertion` and `event-collection` persist it with schema v4.
- `weaveql-types`, `weaveql-ir` and `weaveql-queries` expose source-local projections independently of scope.

## Impact

The author approved the architectural decisions recorded in ADRs 0016–0019.
Keep the public logging interface and delivery policies.
