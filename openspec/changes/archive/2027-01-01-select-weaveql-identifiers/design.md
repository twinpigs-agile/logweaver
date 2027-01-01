# Design

## Context

[ADR 0008](../../../../docs/adr/0008-event-oriented-weaveql-query-model.md)
defines complete logical events. The W4 reader decodes every selected
payload even for navigation.

## Goals / Non-Goals

Bound selection by identifier count. Retrieve event data independently,
without a persistent cursor, temporary tables or a new database identity.

## Decisions

[ADR 0020](../../../../docs/adr/0020-identifier-only-query-results-and-on-demand-event-retrieval.md)
replaces physical delivery only. Keep one lookahead and a contiguous
signed 64-bit ID vector. Use a parameterized VALUES relation with a left
join. Return an ordinal for direct placement without sorting payloads. Cap groups at 64 and the active SQLite
variable limit. Reuse equal statement shapes within the call. Share
immutable duplicate payloads across the response. Check the complete
request count first. Validate IDs, then charge each distinct event before
copying it. Excess data rejects the whole multi-position request. Only
a singleton bypasses the byte target. Empty input requires no SQL.

## Risks / Trade-offs

Explicit SQL ordering may sort large payloads. Compare both plans. Check representative plans,
limits and large attachments. A second read may observe retention. Return
missing positions and never refill from a different query. Compare sparse
viewer reads with full delivery before evaluating further optimizations.
