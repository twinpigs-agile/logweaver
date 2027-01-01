# ADR 0015 — Fixed UTC offsets for WeaveQL calendar operations

- **Date** 2027-01-01
- **Status** Accepted
- **Supersedes** [ADR 0014](0014-calendar-types-and-timezone-aware-temporal-comparisons.md) in part, for zone selection, historical rules, local timestamp resolution and day boundaries.

## Context

The project author approved a fixed-offset model for W3.3. The
[W3.2 verification](../weaveql-temporal-verification.md) recorded a historical
date that different runtimes interpreted differently. Repeating a query
should require only its own temporal inputs and the same event data.

## Decision

Accept a signed offset in minutes from −1439 through +1439, default zero.
Keep it with the original NOW in the caller-owned origin for every chunk,
page, navigation search, retry and incremental interval. A future viewer
may sample the current local offset once or offer an explicit choice. The
executor never consults host timezone settings.

Project an instant T as T + O. Resolve a local literal L as L − O unless
it carries E, in which case use L − E. Project the resulting instant with
O. Every local day spans 86,400 seconds from local midnight. At +60,
11:00 UTC means noon in January, March, July and October alike.

Keep ADR 0014's logical types, Gregorian validation, nanosecond precision,
component comparisons, UTC arithmetic, fixed NOW and persistence decisions.

## Alternatives considered

Retaining named zones reproduces regional changes at the cost of runtime
data dependencies and inconsistent historical results. Resampling the
machine offset during retrieval could change the selection between pages.

## Consequences

The same offset gives repeatable boundaries without a timezone database.
Callers must supply a numeric value to the internal C++ API. A fixed offset
cannot reconstruct a region's historical civil clock. Changing it starts
a new query. Storage and the public logging interface are unaffected.

## Related decisions and specifications

- [SQL generation](0011-weaveql-sql-generation.md) and [execution](0013-pull-based-weaveql-execution.md).
- [IR](../../openspec/specs/weaveql-ir/spec.md), [operations](../../openspec/specs/weaveql-operations/spec.md), [SQL](../../openspec/specs/weaveql-sql/spec.md) and [continuations](../../openspec/specs/weaveql-execution/spec.md).
- [Calendar semantics](../weaveql-temporal-semantics.md) and [viewer design](../viewer-design.md).

- Extended by [ADR 0019](0019-preservation-of-original-event-utc-offsets.md) for original event offsets.
