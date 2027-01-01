## Why

N2 loses the history cursor when increments begin. Its one ID vector hides unfetched matches and a late viewport can evict a newer one. Correct these before introducing a graphical table.

## What Changes

Give each tab two independently scheduled page operations under one origin. Expose sparse ranges and their adjacency. Share bounded immutable event bodies, order viewport completions and subdivide only oversized lists. Wake the service on commits, generation transitions and shutdown. Coalesce refreshes only in the viewer. Exercise recovery and measure the client on loopback.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `local-query-rpc` specifies the native viewer's page, viewport and cache contracts and event-driven publication.
- `daemon-hosting` specifies lifecycle notification without idle timers.

## Impact

Record ADR 0026 under the author's N2.1 direction. Preserve ADRs 0020 and 0022–0025. Reuse the existing error code field for list size limits. Leave the schema, daemon process boundary, scheduling, logging client and WeaveQL semantics intact.
