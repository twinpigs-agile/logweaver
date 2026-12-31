# Design

## Context

[ADR 0008](../../../../docs/adr/0008-event-oriented-weaveql-query-model.md) requires aligned collections, pairwise chain semantics and complete primary predicates. [ADR 0011](../../../../docs/adr/0011-weaveql-sql-generation.md) keeps execution with the caller and requires one parameterized statement.

## Goals / Non-Goals

Correct compatible recursive shapes and preserve NULL positions. Keep local source IDs, the existing IR and a connection-free generator. No new storage or execution mechanism.

## Decisions

Share W1 type unification. Project each operand into its common shape, expanding absent values and keeping tuple presence distinct from component nullability. Keep chain promotion local to each edge. Generate presence directly when the element values are irrelevant. Require an analyzer-created search for the navigation overload.

## Risks / Trade-offs

Test VALUES tables with explicit ordinals against the compound SELECT implementation before changing the limit. Inspect plans for repeated record access. Retain the full predicate where removing comparisons would require rewriting W1 logic. Dynamic list cells remain unsupported.

## Verification outcome

Use an explicit presence slot before each tuple. Missing values repeat NULL across the full subtree. Share one ordered endpoint per source and direction for FIRST and LAST field access. Retain the direct time ranges and original predicate. The local VALUES table reduced SQL length and plan size on the 500-element fixture and allowed longer lists. See the [verification report](../../../../docs/weaveql-sql-verification.md#w21-follow-up).
