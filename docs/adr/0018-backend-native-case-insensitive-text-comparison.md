# ADR 0018 — Backend-native case-insensitive text comparison

- **Date** 2027-01-01
- **Status** Accepted

## Context

Filters need opt-in case-insensitive matching while ordinary comparisons stay case-sensitive. The project author explicitly approved this decision for W4.

## Decision

Apply postfix NOCASE to one compatible comparison or membership. Use backend-native case handling on text leaves. Preserve NULL, non-text values and case-sensitive defaults. Evaluate inside the backend.

## Alternatives considered

Global case settings change unrelated filters. External Unicode tables add deployment dependencies.

## Consequences

SQLite's built-in lower function folds ASCII. Unicode case equivalence may vary by backend. Native folding can limit use of ordinary indexes.

## Related decisions and specifications

- [ADR 0011](0011-weaveql-sql-generation.md) remains in force.
- [weaveql-operations](../../openspec/specs/weaveql-operations/spec.md) and [language reference](../weaveql-language.md).
