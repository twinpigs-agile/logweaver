# Proposal

## Why

Independent flattening can misalign nested tuple components. Navigation can mix source IDs from unrelated analyses and unused projections can consume parameter slots.

## What Changes

Align composite values by W1 types, preserve presence, compile navigation from a single analyzed search and keep numbered slots dense. Review repeated reductions, temporal ranges and explicit list tables using executed local queries.

## Capabilities

### Modified Capabilities

- `weaveql-analysis` owns paired search output.
- `weaveql-sql` defines retrieval overloads, compatible tuple projections, parameter accounting and list representation.

## Impact

Internal compiler and callers, tests and documentation only. ADRs 0008 and 0011 remain in force.
