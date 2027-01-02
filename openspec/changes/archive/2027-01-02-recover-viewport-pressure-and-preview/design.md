## Context

[ADR 0028](../../../../docs/adr/0028-chronological-presentation-index.md) makes timestamps available independently of [body ownership](../../../../docs/adr/0029-viewport-prefetch.md).

## Goals / Non-Goals

Recover affordable bodies without request loops. Suppress intermediate RPC across loop turns without adding timers to normal interaction, painting or database observation. No GUI.

## Decisions

[ADR 0030](../../../../docs/adr/0030-viewport-preview.md) records the extension. Retain refused byte costs only with bounded demand. Use a persistent navigation state in the independent planner. Cancel this consumer's branches on preview and gate all scheduling. A caller supplies a monotonic time and a current index on settlement.

## Risks / Trade-offs

A held drag may show only timestamps. Delayed schedules require an owner to arm one wakeup. Compare three immediate policies and settled preview at fixed cadences with test-only asynchronous latency.
