# ADR 0030 — Cache-only navigation preview and visible pressure recovery

- **Date** 2027-01-02
- **Status** Accepted

## Context

The architect explicitly approved this decision in V0.2.

The V0.1.1 review found that visibility alone failed to signal newly affordable rows. Deferring dispatch by one loop turn also leaves intermediate requests during real gestures.

## Decision

Extend ADR 0029 with explicit cache-only preview throughout a drag. For rapid keyboard or wheel motion expose a configurable one-shot deadline, initially 100 ms from the last movement. Release and explicit navigation act immediately. Preserve the separate 500 ms database refresh policy. Reassess visible local pressure with bounded size metadata and current visible ownership.

## Alternatives considered

Waiting for a quiet interval during a held drag would load intermediate rows. Retrying every refusal on each update would cause repeated requests. A fixed delay on all navigation would penalize ordinary interaction.

## Consequences

A caller classifies movement, preserves the interaction during index changes and arms a single monotonic timer if needed. Timestamps and cached bodies remain available. An oversized body may still require a placeholder.

## Related decisions and specifications

- [Two cache levels](0029-viewport-prefetch.md) and [stable anchors](0028-chronological-presentation-index.md)
- [Presentation](../../openspec/specs/viewer-presentation/spec.md), [RPC](../../openspec/specs/local-query-rpc/spec.md) and [navigation](../viewer-navigation.md)
