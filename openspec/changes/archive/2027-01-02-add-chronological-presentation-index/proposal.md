## Why

The viewer needs to traverse materialized events chronologically as pages arrive from both directions. A single ascending array would shift its entire contents for each earlier page.

## What Changes

Build an independent two-vector index with one fixed partition key, batch mutation, complete-key search and headless anchor resolution. Demonstrate committed handoff from a tab and measure its costs.

## Capabilities

### New Capabilities

- `viewer-presentation` defines chronological materialization and stable anchors.

### Modified Capabilities

None. Retrieval, storage, scheduling and RPC contracts stay intact.

## Impact

Record the architect's choice in ADR 0028. Extend ADR 0027 while preserving ADRs 0020, 0022 and 0026. Add optional build targets, deterministic tests and a synthetic benchmark. No graphical runtime or logging client dependency.
