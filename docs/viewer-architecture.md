# Native desktop viewer architecture

**V0.2 records the design.** There is no graphical executable, Qt dependency
or settings store in this phase. See the [desktop acceptance contract](../openspec/specs/desktop-viewer/spec.md)
and [workspace and interaction guide](viewer-interaction.md).

| Scope | What it covers |
| --- | --- |
| Implemented headless components | [KJ sessions and Tab](rpc-protocol.md#native-session-and-viewer), [chronological index](viewer-index.md), [viewport controller and caches](viewer-prefetch.md) |
| Accepted for the future desktop | Qt Widgets, independent processes and windows, asynchronous snapshots, nonblocking interaction and persistent layouts |
| Proposed integration details | Qt minimum, bridge primitives, snapshot size, settings storage and performance targets |
| Deferred beyond the MVP | [Optimize this query](query-optimization.md), administrative capabilities and PostgreSQL |

## Components and lifetimes

[ADR 0033](adr/0033-viewer-workspaces.md) allows several independent
viewer processes to use the same daemon and database. There is no mandatory
single-instance restriction. Each process owns its application lifecycle,
GUI and KJ threads, sessions, caches and presentation state. Closing it
releases its consumers and leaves other processes and the daemon running.

```text
Viewer A                                         Viewer B
  windows on one or more monitors                 own windows and tabs
    tabs -> virtual tables and editor             own GUI and worker
    bounded presentation bridge                   own caches and sessions
    KJ -> selections -> index -> viewport              |
    native RPC sessions                                |
                 |                                     |
                 +----------- LogWeaver RPC -----------+
                                   |
                       daemon readers and writer
                                   |
                              SQLite today
```

Each window is an independent top-level workspace. Compatible windows
share the process worker, sessions and immutable bodies. Share a cache
only within one continuous database history. The current adapter can
share identical ordered batches on the same connection and cache.
A closing window drops its own interests. Keep deliveries needed elsewhere
alive. A hidden tab can stop speculation and release local bodies while
keeping its index, continuations and navigation state.

Account for all windows together. Include per-tab retrieval arrays and
index capacities, growth peaks, local and shared caches, responses in
flight, queued and displayed snapshots, inspectors and attachment buffers.
Count distinct payload memory separately from per-owner charges. A local
cache ceiling alone cannot cap process memory. Bound pending work per view
and across the process. Prioritize active visible demand over background
speculation and avoid waiting for a slow window to consume a result before
serving another. Exact admission budgets require measurement. Each process
also consumes [daemon connection and operation capacity](rpc-protocol.md#scheduling-and-resource-lifetime).
Report admission failures locally and leave other clients running.

## Table and platform

[ADR 0031](adr/0031-qt-event-table.md) selects C++20, CMake and Qt 6 Widgets
for Windows and Linux with future macOS support. No QML, Qt Quick, JavaScript
or hardware acceleration is required. Plan GPL-3.0-only distribution under
the [project policy](../README.md#licensing) and review the selected Qt components
and packaging before release. Keep the lightweight client free of Qt, RPC
and viewer dependencies.

| Planned type | Responsibility |
| --- | --- |
| `EventTableView : QTableView` | Standard selection facilities, input, scrolling and specialized gestures |
| `EventTableModel : QAbstractTableModel` | Virtual rows from a checked materialized count and bounded local presentation data |
| `EventDelegate : QStyledItemDelegate` | Paint fixed-height rows, clipped fields and readiness feedback |
| `QHeaderView` | Interactive horizontal columns and uniform vertical geometry |

Keep native focus, platform feedback, accessibility, keyboard and mouse
navigation, range selection and both scroll axes. Adapt handlers, delegates
and subclasses first. Exclude QTableWidget and per-event or per-cell Qt
items and widgets. A custom QAbstractScrollArea requires measured evidence
of a material limitation that reasonable adaptations cannot resolve.

**Proposed baseline.** Verify Qt 6.9 or later against the supported toolchains.
Since 6.9, [QHeaderView can avoid per-section storage](https://doc.qt.io/qt-6/qheaderview.html#special-consideration-for-huge-models)
when sections stay uniform. Set the vertical resize mode globally to
`QHeaderView::Fixed` with one default section size. Disable movement and
last-section stretching. Never configure modes by row, resize, hide, swap
or reorder individual vertical sections. Hiding the entire vertical header
is fine. Horizontal columns remain movable and resizable. Avoid measuring
all rows or cells to size the table.

Design for millions to tens of millions of keys. Keep native `std::size_t`
positions. Check counts, offsets and spans before conversion to Qt signed
row numbers. Check row-height products and scroll, clipping and pixel
coordinates independently, including scaling and partially visible rows.
A row count fitting an integer does not establish that its pixel extent
fits. Investigate the effective limits on each supported build. If direct
mapping fails, surface the limit safely. A future windowed model could map
a bounded Qt range onto a checked native base, preserving identity and
pixel anchors when recentering. No windowing policy is selected yet.

## Two principal threads per process

[ADR 0032](adr/0032-viewer-snapshots.md) assigns ownership across **all**
windows and tabs. No dedicated thread is required per window, tab, query,
connection or index.

```text
GUI thread                                  KJ and viewer processing thread
QApplication, windows, menus, toolbars       event loop, capabilities, sessions
tabs, query editor UI, column layout        query inputs, history and increments
table, model, delegates, painting           sorting, merging, index and anchor lookup
input, scrollbars, focus, selection         shared LRU, viewport caches, prefetch
local lightweight presentation              bodies, attachments, snapshot preparation
                       commands ----->
                       <----- snapshots and outcomes
```

The GUI never reads mutable indexes, caches or KJ capabilities. The worker
never touches widgets or calls [GUI model APIs](https://doc.qt.io/qt-6/qabstracttablemodel.html#thread-safety).
Only the GUI updates model counts, issues model notifications and repaints.
The current [Session](../src/rpc/session.hpp) connects at an outer KJ wait
scope. Keep that work off the GUI. Measure its effect on other sessions
alongside the impact of large merges on RPC progress. Consider a separate
presentation processing thread only if index interference proves excessive.

## Asynchronous delivery

Send owned commands for session open or close, query start or replacement,
historical continuation, incremental refresh, desired range, preview start
or finish, inspection, attachment ranges, cancellation and tab suspension
or closure. Return connection state, query diagnostics, materialized counts,
resolved anchors, snapshots or incremental changes, loading, errors,
completion and cancellation asynchronously.

```text
GUI                       bounded bridge                KJ worker
move, draw local rows --> latest demand per view -----> capture current demand
move again -----------> replace obsolete range         resolve keys and anchor
show placeholders                                      prepare available rows
apply if current <------ newest relevant snapshot <--- publish without waiting
redraw changed keys <--- snapshot or bounded update <-- body callback
```

**Proposed bridge.** Use established KJ cross-thread notification and queued
Qt delivery to a GUI-owned receiver. One pending wake can cover a replaceable
slot. Take the newest value and disarm atomically with respect to producers,
or recheck before sleeping. Never enqueue a wake holding a snapshot for
every motion. Coalesce the range and its current gesture together so
release takes effect even if intermediate moves disappear. Keep required
lifecycle transitions, errors and operation outcomes separate. Bound their
admission and report overload before accepting more work. Preserve accepted
outcomes even when an obsolete receiver can no longer display them.
The primitives and queue sizes remain open.

For example, while the worker merges a page, a user drags through 100
positions in window A and releases at row 8,000. The GUI can move through
all 100 positions. If the worker has yet to consume any of them, one
pending demand can describe row 8,000 and the released gesture. It can
start ordinary visible-first loading as soon as it processes that demand.
A query failure in window B must survive this coalescing.

Track the database UUID and continuity generation, connection generation,
logical tab and query incarnation, window receiver, presentation revision
and demand generation. Reject stale deliveries at publication and application.
A snapshot can advance a presentation revision for current demand. Never
regress to an earlier revision or apply a delta against a different base.
After a skipped delta use a fresh bounded snapshot. Coalesce only within
compatible ownership. Route a moved tab to its new receiver. Invalidate a
closed tab before asynchronously cancelling its work. On shutdown stop
admission, retire receivers and let the worker unwind KJ-owned resources
on its loop. Keep the GUI processing events through completion.
Do not make the worker wait for painting or GUI acknowledgment.

### Snapshot and shared event ownership

Illustrative data shape only. The envelope carries the identities and
generations above, including any anchor's source revision and demand.

```text
immutable snapshot
  envelope, first logical row, total materialized rows
  bounded contiguous rows
    copied EventIndexEntry, readiness, optional problem
    optional shared_ptr<const RetrievedEvent>
```

Target roughly five configurable screens of lightweight information,
two before, one visible and two after, clipped to available rows and
budgets. This neither requires five screens of payloads nor changes RPC
batch sizes. Use [committed keys](viewer-index.md#from-a-tab-to-a-viewport)
from either range. Read [local cells](../src/viewer/viewport.hpp) on the
worker and publish available content promptly. The headless provisional
block handoff is separate from this future GUI delivery path.

```text
shared LRU -------------------+
local caches in several tabs -+--> one immutable native event
current or prior snapshot ----+      text and attachment metadata
independent inspectors -------+      binary ranges fetched separately
```

Share immutable strings through their event owner. Never borrow vector
elements, SQLite rows or Cap'n Proto message storage. Never replicate the
whole index on the GUI. A bounded previous snapshot can serve still-valid
rows during replacement. An inspector can outlive eviction. Measure the
cost of releasing last references as well as acquiring them. Consider
bounded deferred reclamation off the GUI if destruction causes pauses.

## Responsiveness invariant

Content may arrive late. Interaction must continue through connection and
recovery, remote validation, query execution, history, increments, sorting,
merging, vector relocation, body and attachment retrieval, cancellation
and future administration. Users must still be able to scroll, select,
switch tabs, edit drafts, change layouts, open available views, cancel,
close a tab or window and initiate shutdown. This design cannot guarantee
real-time scheduling on arbitrary systems.

Never synchronously wait on a worker, RPC, database or index, make a
synchronous cross-thread call, use blocking queued connections or disguise
blocking work with nested event loops. Hold no GUI-needed lock across
expensive work. Bound GUI costs by the visible presentation. Neither
`data()` nor painting may schedule retrieval, call KJ, touch a mutable
cache, execute a query or perform expensive work. Keep viewport demand
in the interaction path. Avoid converting an entire large message to
QString for a clipped cell. Consider bounded display string caches.
Changing time display affects visible formatting without a global pass.
Ordinary scrolling never rebuilds the entire model.

## Future graphical acceptance

These are planned experiments. The [index](viewer-index.md#implications-for-the-desktop-viewer)
and [navigation measurements](viewer-navigation-latency.md) cover headless
costs only. Record hardware, OS, toolchain, Qt version, scale and workload.

| Exercise | Acceptance observation |
| --- | --- |
| Open one million materialized rows and ten million where supported | Measure added Qt memory against the same headless data. Verify uniform sections, checked limits and correct last-row access. |
| Scroll fully cached rows, then unloaded bodies with delayed replies | Input moves the view in both cases. Measure readiness separately. |
| Stall the worker for two seconds, then independently delay retrieval for two seconds | Continue scrolling beyond the snapshot, moving selection and switching tabs before release. Only current content fills in afterwards. |
| Scroll during a large chronological merge and separately during vector reallocation | No GUI wait on the index. Record worker and RPC delays independently. |
| Reverse rapidly, pause a drag, release, switch and close tabs during retrieval, replace a query during history loading | No intermediate drag fetch, unbounded pending ownership or stale redraw. |
| Backfill around a clipped anchor, navigate again before resolution and follow late arrivals | Check [anchor cases](viewer-navigation.md#future-viewport-verification) and reject the outdated placement. |
| Resize, reorder, hide, save and restore columns, then reset to factory | Check the user default survives reset and selection is unchanged. |
| Move and duplicate tabs across monitors, close a slow shared consumer, then exit one of two processes | Other views and ingestion progress. Restore independent layouts and geometry after overlapping saves. |

Measure GUI event-loop latency, scrolling frame times, longest pauses and
input-to-visible-movement latency. Aim initially for about 60 FPS on suitable
desktops. Record snapshot preparation, publication, replacement and release
times and peak pending memory. Time event body availability separately,
including intentional settlement and delivery. A fast content response
alone cannot establish smooth scrolling.
