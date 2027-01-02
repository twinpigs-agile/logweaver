# Desktop workspace and interaction

**Future graphical requirements.** The [architecture](viewer-architecture.md)
defines thread ownership and resource limits. The [navigation guide](viewer-navigation.md)
covers search, relative movement, anchoring, Follow Tail and the timing of
body requests.

## Windows and tabs

Reserve nearly all of each window for the event table. Use a conventional
menu, compact toolbar, independent tabs and compact status bar. Offer a
dense keyboard and mouse workflow with shortcuts. Keep auxiliary tools
on demand. No large sidebar, inspector or query editor must stay open.
Split views inside one window are a later enhancement.

Under [ADR 0033](adr/0033-viewer-workspaces.md), users can open another
top-level window in the same process or start another independent process.
Place windows on different monitors. Each manages its own tabs, active
selection, geometry, toolbar and panel arrangement. Changes to queries,
layouts, navigation or Follow Tail in one window leave other views alone.

| Action | Expected behavior |
| --- | --- |
| Duplicate a view into another window | Reuse the chosen query and presentation as a starting point. Give the copy independent navigation, execution and selection state. |
| Move a tab into a separate window or between compatible windows in the same process | Keep one logical view, its current position and pending work. Retire the old presentation receiver before accepting deliveries in the destination. |
| Deactivate a tab | Allow suspension of speculative prefetch and trimming of local body references. Keep the lightweight index and navigation context. |
| Close a window | Stop only its remaining consumers. Preserve work needed in other windows and keep them interactive during cleanup. |
| Exit one instance | Close its own resources. Other instances can continue against the same daemon. |

A tab owns or references a connection and established database history,
main WeaveQL program and parameter values, separate history and increment
contexts, chronological index, viewport cache, position, selection,
navigation filters and history, Follow Tail, columns and display time.
This logical grouping spans the [two threads](viewer-architecture.md#two-principal-threads-per-process).
Sharing a connection never couples the tabs' acknowledgments or scroll positions.

## Column layouts

[ADR 0034](adr/0034-event-table-layouts.md) makes column configuration
independent of the query. Drag a column header to reorder it and resize it
interactively. Offer a header context menu and a column editor for visibility,
order and widths. Make hidden fields available again from the editor.
Changing presentation alone never requires a new selection. A newly exposed
field can use the ordinary asynchronous body path.

Candidate fields include event time, severity, hostname, process name, PID,
thread ID, tag, message, attachment metadata, reception time, original UTC
offset, ingestion ID, storage ID and original event counter. Initial columns
and localized labels remain open. Column gestures never sort events.
Use filters or navigation to find related records.

Apply a valid saved query or view override when present. Otherwise use
the user's saved default for new views, then factory settings.

| Command | Effect |
| --- | --- |
| Restore factory layout | Apply the built-in configuration here. Preserve the user's default. |
| Apply my default | Load the saved user layout into this view. |
| Save as my default | Set the current layout as the starting point for new views. Leave other open views alone. |
| Save for this view or query | Keep a local override without changing the shared default. |

Persist stable symbolic IDs such as `event_time` with order, visibility and
width. The names are illustrative. Positions, translated titles and opaque
header state alone cannot identify columns across releases.

**Proposed recovery rules.** Validate saved data before changing the header.
Keep the first valid entry for each known ID, skip duplicates and retired
IDs and supply defaults for missing fields. Replace invalid widths with
usable defaults within current bounds. Offer newly introduced columns in
the editor and preserve the relative order of compatible ones. If nothing
usable remains, or the format is missing or incompatible, try the next
default and ultimately provide a visible factory layout.

### Saving concurrent workspaces

Distinguish explicit application-wide preferences such as the user default
from workspace sessions and per-window geometry, monitor placement, toolbar,
panels and view overrides. Two instances must be able to save and restore
independent sessions without overwriting another active workspace on exit.
A restored query still requires [database continuity](viewer-design.md#ownership-from-delivery-to-display)
before reusing positions.

One candidate is a versioned record per workspace and window plus separate
preference keys. Write only changed records, detect conflicting revisions
of the same workspace and preserve both versions or resolve the conflict
explicitly. Avoid writing an old global settings snapshot during shutdown.
When a monitor disappears, restore windows within the available desktop.
QSettings is a candidate. Storage, concurrent update coordination, conflict
UI and session restore policy remain undecided. Assume no exclusive access
to user settings.

## Scrolling before data arrives

Move the scrollbar, focus and desired position on the GUI immediately.
Use a compatible snapshot for covered rows. Outside it, keep accepting
movement, request the newest range asynchronously from the interaction
handler and leave uncovered cells empty or marked as pending. Never show a
previous occupant's text at a new position. Within the materialized extent
the user can traverse positions even if the worker is stalled. Beyond that
extent, distinguish a relative request from a known row or confirmed end.

| Information available | What the table shows |
| --- | --- |
| Complete event | Configured fields from the immutable body |
| Index entry only | Original timestamp and placeholders for other fields |
| Retrieval underway | Available data and subtle shared loading feedback |
| No key yet | Empty or loading cells without inventing identity |
| Event removed or unavailable | Explicit missing-event indication |
| Retrieval failed | Suitable error or pressure indication, distinct from confirmed removal |
| Connection unavailable | Connection status alongside compatible cached content |

Keep a selection on an unloaded position provisional until a compatible
snapshot establishes its key. Bind inspection and filtering to confirmed
identities and values. A placeholder cannot stand in for an event.

These are presentation cases. The [five native readiness states](viewer-prefetch.md)
describe known keys. An absent snapshot row and connection status are
separate concerns. Avoid per-cell widgets, timers and active animations.
Use shared feedback without modal progress dialogs for ordinary retrieval.

## Selection, inspection and filtering

Every event occupies one fixed-height row. Clip to column width and optionally
show visible separators for embedded line breaks. Preserve original text.
Hover offers a multiline tooltip with available original content.

**Shift-click** opens a separate non-modal inspector. Allow several inspectors
to coexist. Each retains its own immutable event once available, independently
of scrolling, selection changes, viewport replacement, query changes and
cache eviction. Allow viewing and copying full event information. Request
binary attachment ranges separately against the original history. Retained
text can remain readable when an attachment has expired.

**Ctrl-click** on a suitable value constructs or extends a condition.
Its destination and combination rules remain open. Candidates are the
primary query, a navigation filter or a separate additional expression.
These gestures have application-specific meanings. Preserve standard
keyboard navigation and accessible single, additive and range selection.
Provide alternative selection actions through keys or commands wherever
the mouse gestures conflict with Qt defaults. Exact bindings remain open.

## Time commands

Expose [time navigation](viewer-navigation.md#clipboard-time-navigation)
through the Navigation menu, the table context menu and configurable
shortcuts where practical. Leave key assignments open.

- **Copy Time** uses the current event key even if its body is loading,
  missing or evicted. Without a key there is no occurrence time to copy.
- **Go to Time from Clipboard** reads text on demand and requests a jump.
  Explain malformed, unsupported or out-of-range input without moving.
- **Go to Time...** opens an editable dialog. Optionally offer compatible
  clipboard text as a starting value. Permit manual input and correction,
  validate before applying and use the same lookup on confirmation.

Use the standard system clipboard through Qt on the GUI thread. Keep
validation bounded and send index work asynchronously. Neither painting
nor clipboard changes trigger navigation. A successful jump suspends
Follow Tail and supports Back. Automatic synchronization is outside the MVP.

## On-demand WeaveQL editor

Hide and reopen the editor and allow detachment where practical. Keep the
multiline draft and its parameter declarations and values separate from
the running selection. A diagnostic or abandoned edit leaves the table
usable. Offer query history, save and reopen, apply to this view and open
results in a new view.

Plan syntax highlighting, syntax and semantic diagnostics with navigation,
context-aware completion and field and function information. Prefer the
[native lexer and parser](weaveql-language.md) and semantic analyzer for
local assistance. Validate against the connected server for compatibility.
Keep expensive analysis off the GUI and reject diagnostics for obsolete
drafts. Preserve the distinction between the [main and navigation predicates](viewer-navigation.md#find-an-event-without-losing-its-neighbors).
[Optimize this query](query-optimization.md) belongs after the MVP.
