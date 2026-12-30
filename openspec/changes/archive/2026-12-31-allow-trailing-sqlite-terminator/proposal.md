# Proposal

## Why

SQLite can omit the final statement terminator from stored DDL. A single optional terminator should not prevent reopening a compatible database.

## What Changes

Allow one final semicolon on either side of definition comparison, including surrounding comments. Preserve internal and quoted semicolons and reject extra terminators against either supported form.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `sqlite-persistence` — specify how the existing comparator treats the end of a statement.

## Impact

Limited to the comparator, tests and compatibility documentation. ADR 0006, schema version 1, creation literals, migration and persistence are unchanged.
