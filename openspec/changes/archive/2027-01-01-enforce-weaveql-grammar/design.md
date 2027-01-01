# Design

## Context

The W4 parser climbs precedence from a minimum. Prefix NOT bypasses that
minimum. The infix loop can restart a tighter operation after a postfix
test or a comparison with an explicit end.

## Goals / Non-Goals

Enforce the published EBNF for every expression entry point. Preserve IR
shape for legal expressions and keep direction and typing in analysis.

## Decisions

Retain [ADR 0017](../../../../docs/adr/0017-textual-weaveql-grammar-and-parser-architecture.md)
and [ADR 0018](../../../../docs/adr/0018-backend-native-case-insensitive-text-comparison.md).
Pass the minimum to prefix parsing. Close the comparison level after
one comparison or NULL test. Keep ordered edges inside comparison parsing.
A recursive grouped expression gets fresh bounds. Checking the IR later
would lose grouping information and the position of the invalid token.

## Risks / Trade-offs

A blanket ban on repeated predicates would reject legal repeated NULL
tests. Verify these, negative matches and grouped operands with table
tests. Previously tolerated ambiguous filters need explicit parentheses.
