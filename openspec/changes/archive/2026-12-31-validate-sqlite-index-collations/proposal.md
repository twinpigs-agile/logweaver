# Proposal

## Why

A matching column name can hide an index collation unsuitable for ordinary range searches.

## What Changes

Check effective key metadata for both required indexes at open. Accept equivalent formatting and either traversal direction.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `sqlite-persistence` — Check effective key metadata for both required indexes at open. Accept equivalent formatting and either traversal direction.

## Impact

Schema 3 and the ingestion and compatibility decisions in ADRs 0007 and 0010 stay intact. Incompatible indexes cause a database error without repair.
