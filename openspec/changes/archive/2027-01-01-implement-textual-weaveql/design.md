# Design

## Context

W4 extends [the event model](../../../../docs/adr/0008-event-oriented-weaveql-query-model.md),
[pull execution](../../../../docs/adr/0013-pull-based-weaveql-execution.md) and
[fixed offsets](../../../../docs/adr/0015-fixed-utc-offsets-for-weaveql-calendar-operations.md).
Retain exact numeric comparisons and parameterized SQLite delivery.

## Goals / Non-Goals

Compile UTF-8 directly to existing IR. Keep the public client API,
transport and viewer outside this change.

## Decisions

- [Typed external execution parameters](../../../../docs/adr/0016-typed-external-execution-parameters.md)
- [Textual WeaveQL grammar and parser architecture](../../../../docs/adr/0017-textual-weaveql-grammar-and-parser-architecture.md)
- [Backend-native case-insensitive text comparison](../../../../docs/adr/0018-backend-native-case-insensitive-text-comparison.md)

Resolve declarations once and share immutable validated data by value ownership.
Use exact decimal duration conversion. Carry source positions with expressions.
Bind parameters as data. Preserve alignment by sharing the base of field projections.

## Risks / Trade-offs

Limit nesting and complexity before recursive analysis. Match names using ASCII.
Native case folding is backend dependent. Test independent stages, then execute
all tutorial programs against synthetic data and run the regression matrix.

## Approved source offset extension

[Preservation of original event UTC offsets](../../../../docs/adr/0019-preservation-of-original-event-utc-offsets.md)
adds two signed bytes at record byte 101 and a nullable INTEGER in SQLite.
Prepare three UTC intervals at explicit or lazy first-write initialization and in daemon maintenance outside storage ownership. Publish one 44-byte block with a separate CRC under the storage mutex. Read only this block on writes. Bind source
calendar projections to each event, retaining UTC for ordering and arithmetic.
Compare v7/v8 ordinary logging and v3/v4 page usage on synthetic workloads.
