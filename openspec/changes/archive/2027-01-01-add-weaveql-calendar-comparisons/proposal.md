# Proposal

## Why

A calendar day or recurring local hour can contain a different elapsed interval across zone transitions. Callers need calendar filtering without changing stored UTC instants.

## What Changes

- Add validated date and time values, symbolic local timestamps and explicit offsets to the C++ IR.
- Compare using the requested IANA zone and preserve indexed date bounds, full temporal precision and caller-owned context.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `weaveql-types` and `weaveql-ir` describe the values and literals.
- `weaveql-analysis` and `weaveql-operations` cover scope, compatibility and component extraction.
- `weaveql-sql` and `weaveql-execution` specify lowering, zone lifetime and diagnostics.

## Impact

Extend ADR 0008 and ADR 0013 through the author-approved ADR 0014. Preserve ADRs 0011 and 0012. No parser, logging or persistence changes.
