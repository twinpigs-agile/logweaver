# ADR 0029 — Two-level event body caching and viewport-driven prefetch

- **Date** 2027-01-02
- **Status** Accepted

## Context

The architect approved two cache levels and local-only painting. Index
entries remain useful while bodies load. One shared LRU alone can lose
a visible row under pressure from another tab.

## Decision

Share immutable bodies within a continuous database history. Each tab
also retains references within independent count and byte limits,
evicting distant chronological rows first. Allow a separate bounded
visible overflow and independent inspection ownership. Keep bodies
and binary content out of the chronological index. Cache no binary data.

Drive bounded demand from viewport updates. Prioritize visible rows,
then adjacent and speculative rows. Reuse overlapping work, invalidate
obsolete completions and suspend inactive demand. Painting may only
inspect local state. It must never start retrieval or wait for RPC.

## Alternatives considered

Per-row ownership scales with the materialized result. One latest-only
request loses useful overlap. Unlimited pinning defeats memory limits.
Timer polling introduces avoidable idle work.

## Consequences

A complete RPC result can update part of a viewport. Some visible rows
may need placeholders under pressure. Independent inspection can outlive
retention. Tab budgets and outstanding responses require separate accounting.

## Related decisions and specifications

- [Shared bodies](0026-viewer-selections-and-cache.md), [timestamps](0027-event-index-timestamps.md) and [index](0028-chronological-presentation-index.md)
- [Presentation](../../openspec/specs/viewer-presentation/spec.md), [RPC](../../openspec/specs/local-query-rpc/spec.md) and [viewport implementation](../viewer-prefetch.md)
