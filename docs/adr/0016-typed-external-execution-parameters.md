# ADR 0016 — Typed external execution parameters

- **Date** 2027-01-01
- **Status** Accepted

## Context

Analyzed filters must accept fresh data without parsing again. Readers can resume an earlier position after other queries have run. The project author explicitly approved this decision for W4.

## Decision

Resolve built-ins, declared parameters and LET bindings in one ASCII case-insensitive namespace. Reserve NOW. Separate declared shapes from validated data. Share immutable values through the caller-owned origin and use SQLite bindings for each retrieval.

## Alternatives considered

Embedding values in source would require quoting and repeated analysis. A server registry would introduce session lifetime and cleanup.

## Consequences

Every new set starts a new logical query. Large values can be shared by continuations. A nullable scalar keeps its declared type.

## Related decisions and specifications

- [ADR 0013](0013-pull-based-weaveql-execution.md) remains in force.
- [weaveql-execution](../../openspec/specs/weaveql-execution/spec.md) and [language reference](../weaveql-language.md).
