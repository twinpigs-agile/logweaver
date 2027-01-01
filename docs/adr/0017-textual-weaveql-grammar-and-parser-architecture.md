# ADR 0017 — Textual WeaveQL grammar and parser architecture

- **Date** 2027-01-01
- **Status** Accepted

## Context

The viewer needs editable queries, standalone searches and diagnostics without duplicating the existing event semantics. The project author explicitly approved this decision for W4.

## Decision

Use a handwritten UTF-8 lexer and recursive-descent C++20 parser producing the existing owning IR. Retain byte spans and editor coordinates. Keep semantic checks in analysis, execution in the backend and pagination in the caller.

## Alternatives considered

A parser generator adds a build dependency. A second persistent syntax tree duplicates expression structure and ownership.

## Consequences

The parser can run without SQLite. Explicit limits bound nesting and work. The project owns the grammar and diagnostics.

## Related decisions and specifications

- [ADR 0008](0008-event-oriented-weaveql-query-model.md) remains in force.
- [weaveql-language](../../openspec/specs/weaveql-language/spec.md) and [language reference](../weaveql-language.md).
