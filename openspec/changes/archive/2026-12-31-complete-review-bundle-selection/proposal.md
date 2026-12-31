# Proposal

## Why

The review packer reuses the path annotator filter, so reviewers miss the public C API and build inputs.

## What Changes

Separate review selection from annotation and check full and pending inventories on Git Bash and Linux.

## Capabilities

### New Capabilities

None.

### Modified Capabilities

- `source-preparation` — Separate review selection from annotation and check full and pending inventories on Git Bash and Linux.

## Impact

Developer tools and documentation only. Preserve the four outputs and existing markers. No product architecture changes.
