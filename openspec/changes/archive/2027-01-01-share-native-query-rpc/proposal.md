## Why

N1 showed ordered callbacks and short reads on a sequential fixture. A single daemon needs to serve several viewers without coupling writer progress to their delivery or cancellation.

## What Changes

Extract optional server, pool, session and viewer components. Bound admission, coalesce committed state, test cancellation, shutdown and real retries. Host optional RPC directly in logweaverd. Measure writer progress and end-to-end application latency.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `local-query-rpc` adds shared scheduling, observation, resource and session contracts.
- `daemon-hosting` adds a disabled-by-default in-process loopback service.
- `configuration` defines opt-in RPC settings.

## Impact

ADR 0025 defines the process boundary. Internal SQLite cancellation remains independent of KJ. Preserve default daemon behavior, client ABI and persistent formats.
