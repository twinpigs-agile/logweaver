## Why

Visible pressure refusals can outlive competing rows. Same-turn dispatch coalescing alone still fetches intermediate positions across loop iterations.

## What Changes

Reconsider affordable visible refusals, add persistent cache-only preview and expose one monotonic settling deadline. Verify real loopback traffic under controlled additional latency.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `viewer-presentation` gains automatic pressure recovery and navigation timing.
- `local-query-rpc` suppresses dispatch across loop turns during preview.

## Impact

Extend ADR 0029 via ADR 0030. Preserve the two levels, local painting, selection and database refresh semantics. No changes to the wire or persistent formats.
