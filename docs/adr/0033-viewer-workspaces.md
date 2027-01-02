# ADR 0033 — Independent viewer processes and windows

- **Date** 2027-01-02
- **Status** Accepted

## Context

Users can compare incidents on several monitors and run unrelated
workspaces against one daemon. The architect explicitly approved both
forms of simultaneous use in the V0.2 clarification.

## Decision

Allow multiple independent viewer processes and multiple independent
top-level windows per process. Each process owns its threads, sessions,
caches, presentation and lifetime. Windows keep separate tabs and UI
state. Share the worker and compatible resources within a process.
Scope cancellation to the departing consumer. Separate user preferences
from independently saved workspace state across simultaneous instances.

For the approved [time transfer](../viewer-navigation.md#clipboard-time-navigation),
use the system clipboard. Views exchange a textual UTC instant without
discovery, dedicated IPC or an ongoing synchronization relationship.

## Alternatives considered

A mandatory singleton prevents independent lifecycles. Requiring a
process or worker per window increases resource use and complicates
sharing in-flight work.

## Consequences

Budget across windows and tabs and preserve progress for active windows.
Each process competes within daemon limits. Tab transfers need safe
delivery routing. Session restoration must account for concurrent saves.

## Related decisions and specifications

- [Daemon](0025-single-process-daemon.md), [shared bodies](0026-viewer-selections-and-cache.md) and [threading](0032-viewer-snapshots.md)
- [Desktop contract](../../openspec/specs/desktop-viewer/spec.md) and [workspace actions](../viewer-interaction.md)
