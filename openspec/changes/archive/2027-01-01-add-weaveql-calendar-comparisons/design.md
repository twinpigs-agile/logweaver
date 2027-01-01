# Design

## Context

[ADR 0014](../../../../docs/adr/0014-calendar-types-and-timezone-aware-temporal-comparisons.md) extends [the event model](../../../../docs/adr/0008-event-oriented-weaveql-query-model.md) and [caller state](../../../../docs/adr/0013-pull-based-weaveql-execution.md). Preserve [one statement](../../../../docs/adr/0011-weaveql-sql-generation.md) and [exact comparisons](../../../../docs/adr/0012-exact-mixed-numeric-comparisons.md).

## Goals / Non-Goals

Extend the existing typed IR and backend without parser, client, protocol or format changes.

## Decisions

Resolve local date-times at generation. Carry an owned zone name through the origin. Use distinct comparison and list unification rules. Normalize local date cuts near transitions and retain exact component predicates where a single UTC threshold is insufficient. SQLite helpers cache named zones per expression and split seconds from fractions before applying offsets. The existing logging path is untouched.

## Risks / Trade-offs

Zone databases differ across runtimes. Test independently specified instants, transitions, signed extremes and statement cleanup. Record runtime versions. Preserve a UTC path without zone lookup.
