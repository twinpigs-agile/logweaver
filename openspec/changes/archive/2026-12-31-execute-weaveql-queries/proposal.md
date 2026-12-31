# Proposal

## Why

The W2 compiler produces statements. Local callers also need bounded retrieval without retaining a read snapshot while processing results.

## What Changes

Implement pull-based C++ event retrieval, individual lookup and separate attachment ranges. Keep one original clock and explicit caller-owned continuation coordinates. Replace the delivered blob with its length.

## Capabilities

### New Capabilities

- `weaveql-execution` covers execution, ownership, pages, intervals, lookups and diagnostics.

### Modified Capabilities

- `weaveql-sql` defines the metadata-only physical layout.
- `weaveql-queries` clarifies logical events and execution order.
- `weaveql-ir` fixes NOW across continuations.

## Impact

ADR 0013 clarifies ADR 0011. Share schema checks with the writer. No change to persistence, logging or the language surface.
