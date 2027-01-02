# ADR 0034 — Persistent event table layouts

- **Date** 2027-01-02
- **Status** Accepted

## Context

The same incident can call for a compact timeline or detailed process
columns. The architect approved persistent user-configurable layouts
independent of event selection in V0.2.

## Decision

Store visibility, order and widths by stable symbolic column ID. Support
a user default for new views and optional view or saved-query overrides.
Distinguish factory reset, applying the user default and saving a new
default. A layout change alone never reruns a selection.

## Alternatives considered

Numeric positions can change meaning as columns evolve. An opaque header
blob alone cannot express how to recover individual settings.

## Consequences

Validate on load, recover compatible fields and fall back to usable
defaults. Keep new columns discoverable. Settings technology, localized
labels and initial composition remain open.

## Related decisions and specifications

- [Event model](0008-event-oriented-weaveql-query-model.md) and [workspaces](0033-viewer-workspaces.md)
- [Desktop contract](../../openspec/specs/desktop-viewer/spec.md) and [layout recovery](../viewer-interaction.md#column-layouts)
