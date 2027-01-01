# Proposal

## Why

W4 accepts ungrouped logical operands and lets tighter operators follow
completed predicates. This can assign unintended meaning to filters or
produce misleading type errors.

## What Changes

- **BREAKING** Reject previously accepted expressions that violate W4 precedence.
  Identify the offending operator in programs and navigation expressions.
- Exercise all levels with IR comparisons, diagnostics and local SQLite queries.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `weaveql-language` specifies grouping boundaries and parser diagnostics.

## Impact

The internal parser, tests and language reference change. ADRs 0017 and
0018 still apply. Existing IR, semantic checks, SQL generation, client
interfaces and storage formats are preserved.
