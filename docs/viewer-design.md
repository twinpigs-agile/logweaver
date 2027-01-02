# LogWeaver desktop viewer

**Future design.** This document describes how the viewer should behave.
W1 provides the query representation and static analysis. W2 adds
[SQL generation](weaveql-sql-generation.md) for explicit retrieval contexts.
W3 provides [local execution](weaveql-query-execution.md).
[N2.1](rpc-protocol.md) implements a headless tab model and an optional
loopback service within the [daemon](adr/0025-single-process-daemon.md).
The graphical application and external deployment remain future work. The [textual language](weaveql-language.md) runs through the local C++ executor.

## Direction and technology choices

The agreed target is a native desktop application. An initial release need
not include a browser interface. A user should be able to inspect an older
incident while new events arrive, without downloading the entire history or
losing the event being read.

C++ is the project's primary language. C++ and Qt are preferred for the
desktop interface. Distribution under the project's GPL policy is intended,
subject to reviewing the selected Qt components and their licensing
requirements. A Python API is desirable later for integration. Neither
the choice of Qt components nor a Python interface is settled.

## Event table and inspection

The event table occupies most of the main window. Open the WeaveQL
editor on demand. Each event occupies exactly one fixed-height row,
regardless of message length or embedded line breaks. Show the full
multiline text in hover tooltips and independent inspection windows.
A fixed height keeps scroll calculations independent of body loading.

Shift-click opens a separate non-modal inspection window. Each window
retains its own immutable event reference. Multiple windows may remain
open through scrolling, query replacement, retention and cache eviction.
Request attachments separately while the original history is available.

Ctrl-click on a suitable cell should construct or extend a condition
from its value. The destination and combination rules are open. It
could affect the primary query, a navigation predicate or a separate
filter. N2.1 implements no graphical controls.

## Select events, then choose a view

Under [ADR 0008](adr/0008-event-oriented-weaveql-query-model.md), the main
[WeaveQL query](../openspec/specs/weaveql-queries/spec.md) selects complete
events using a predicate. No SELECT clause or arbitrary result projection
is required. The viewer can hide columns, reorder them, adjust widths and
format times or attachments without changing selection or event identity.

For example, a user could request the preceding hour with an ordered chain.

```text
$NOW - 1h <= time <= $NOW
```

These ordinary comparisons establish the time scope shared by every nested
selection. A nested predicate can narrow its own results. A historical page
must use the original value of `$NOW` even if the user returns an hour later.

### Choose one offset when starting a query

Under [ADR 0015](adr/0015-fixed-utc-offsets-for-weaveql-calendar-operations.md), the future viewer may
read the user's current UTC offset once or let the user specify a fixed
offset. Pass the resulting signed minutes to the executor and show the
choice alongside the query. Omission means UTC. For example, +60 shows
11:00 UTC as noon in both January and July, even where historical civil
time differed. See [calendar semantics](weaveql-temporal-semantics.md).

Keep that number with the original clock sample when saving the selection.
A change to the machine clock or location leaves the query unchanged.
Choosing a new offset starts a new logical query. This is viewer guidance.
The C++ executor already accepts the number and performs no host lookup.

### Display the original event clock

The viewer may show UTC, the viewer-selected fixed offset or the original
local time with the saved signed minutes. Mark unknown offsets explicitly
and label any fallback as UTC. Two identical local clock readings can denote
different instants. Changing display mode preserves the query, its parameters,
ingestion order and selection. A change to the query execution offset starts
a new query. See [original event offsets](source-offsets.md).

### Three coordinates

| Coordinate | Meaning | Viewer use |
| --- | --- | --- |
| `(storage_id, counter)` | Original event identity | Locate a known event and keep its selection stable |
| `time` (stored as `utc_ns`) | Time of occurrence | Filter by time or jump to an incident |
| `ingestion_id` | Arrival position in one database history | Page in either direction and resume incremental reads |

[ADR 0007](adr/0007-database-local-event-ingestion-sequence.md) defines the
database-local sequence. Clocks on different machines can disagree and
events can arrive late. Occurrence time alone cannot order delivery.
The same event can have different ingestion positions in two databases.
Keep continuation information with its database history. A restored or
replaced history can require a fresh start.

The ingestion position is delivery metadata outside the event fields.
[Retention](../openspec/specs/event-retention/spec.md) can remove events
and leave gaps. A watermark bounds insertions without pinning any rows.

## Two independent ways to continue

The caller keeps the complete logical context returned with the first page.
The server should be able to process a continuation without a persistent
per-viewer query session or a transaction spanning user interactions.

| Value held by the caller | When it changes |
| --- | --- |
| Initial history watermark H | Captured on the initial request and fixed for that historical view |
| Historical navigation position P | Advances or retreats when the user pages |
| Acknowledged incremental watermark L | Starts at H and advances when an interval is fully processed and acknowledged |
| Pending interval upper watermark U and continuation position C | Fixed U and moving C while a limited response is being drained |

### Browsing a fixed history

The initial response returns H and enough information to continue. Each
historical request carries the original query, H, a relevant position P,
direction, page size and the execution context, including the original
`$NOW` and fixed offset. Main and nested selections see only history through H. A forward
page resumes strictly above the relevant edge of the last page. A backward
page resumes strictly below its opposite edge. The bound H applies in both
directions, including while the user receives new events independently.

These requests share a logical insertion horizon. If retention deletes a
row, revisiting its former page may yield different surviving events.

### Receiving newly arrived events

The caller explicitly requests an incremental read through the execution
interface. WeaveQL needs no subscription syntax or `@FOREVER` constant.

1. Send the last acknowledged position L. The server captures a new upper
   watermark U. The main candidates are newly ingested events in `(L, U]`.
2. Evaluate nested queries over the complete applicable history through U,
   including earlier events, subject to the common time constraints. A new
   arrival can affect a nested result without causing previously delivered
   events to be selected again.
3. If a response is limited, retain U and resume after the acknowledged
   position C in the same interval. Never advance past an undelivered
   match. Preserve the execution context for the rest of that interval.
4. Once the interval is fully evaluated and its results acknowledged, advance
   L to U. This is valid even if no events matched. Later arrivals belong
   to a subsequent interval.

For example, let H and L start at 100. The reader pages backward from P = 80
while a new interval ends at U = 110. Suppose 103, 107 and 109 match. A
two-event page ends at C = 107. The next request must still consider 109,
even if newer events have arrived. After completion L becomes 110. Neither
H nor P changes as a result of these updates. A subsequent fully evaluated
interval with no matches can advance L again.

An event that occurred yesterday and arrived today is a new candidate.
The time predicate still applies. The viewer decides how to label or display
late arrivals. The original NOW and offset remain fixed across all intervals
and retries. A fresh query samples a new time. Preserve the database UUID on every resume. Transport encoding remains open.

## Search without losing context

The **main predicate** defines the history being viewed. A **navigation
predicate** finds a position inside that history. For example, a reader
can move between events matching `severity >= @error` and still see nearby
info and debug events. [ADR 0009](adr/0009-ascending-severity-codes.md)
defines that severity ordering.

See [viewer navigation](viewer-navigation.md) for named filters, contextual
search, bookmarks and restoration of historical views.

## Relative movement through an unknown history

The vertical scrollbar rests at the center. Each drag requests a signed
distance in matching events from the position captured at the start of the
gesture. Readers can navigate before the total number of matches is known.
The [navigation design](viewer-navigation.md#proposed-displacement-curve)
describes the experimental curve and the distinction between matching
event counts and database ingestion positions.

## Chronological presentation

Under [ADR 0027](adr/0027-event-index-timestamps.md), the future table's
only normal order is ascending `(utc_ns, ingestion_id)`. Other fields
support filters and navigation. Order the entries currently available,
even for a partial selection. Any subsequent historical or incremental
page can insert events anywhere at the next update. There is no maximum
lateness. V0 implements [ADR 0028](adr/0028-chronological-presentation-index.md).
The [presentation index](viewer-index.md) merges committed batches into
two contiguous vectors around the first batch's fixed median. A tab's
historical and incremental matches can both occur on either side.
Finding the next chronological match across unmaterialized history
remains open.

### Stable viewport anchoring

The anchor identifies an event by `ingestion_id` in a verified database
history. Its chronological key tells the viewer where to look. Its screen
coordinate tells the viewer where to draw it. Neither determines identity.

Before changing the presentation, anchor the selected event if visible.
Otherwise anchor the event at the vertical center of the table. Keep
an off-screen selection without scrolling to it. Save the database UUID,
ingestion ID, original UTC nanoseconds and the anchor row's vertical
pixel coordinate relative to the viewport, including any clipped portion.

At the next configured update, place new entries at their chronological
positions, including older arrivals, historical gap fills and resumed
pages. Restore the same anchor at the same pixel coordinate where possible.
Keep selection by identity. Follow Tail instead keeps the newest
chronological edge at the bottom. See the [restoration rules](viewer-navigation.md#restoring-the-viewport)
and [future graphical checks](viewer-navigation.md#future-viewport-verification).

N2.2 supplies the index metadata. V0 resolves an anchor to a new row
and signed pixel offset, or returns a bottom alignment for Follow Tail.
The graphical viewer will choose a visible anchor, clamp and render.

## Ownership from delivery to display

Each logical query keeps [lazy body retrieval](adr/0020-identifier-only-query-results-and-on-demand-event-retrieval.md)
and [independent ranges](adr/0026-viewer-selections-and-cache.md).
Each range owns a contiguous array of ingestion IDs paired with original
UTC nanoseconds. The
[headless model](../src/rpc/viewer.hpp) shares one program, navigation
expression, declarations, values, database UUID, H, fixed NOW and offset.
Once the first block establishes this origin, a tab may run one historical
page and one incremental page concurrently. Neither operation requests
the next page on its own. The two arrays have independent provisional
suffixes, committed counts and retry positions. New events can affect
a later nested predicate without changing earlier matches. The combined
view can differ from a fresh evaluation.

Each logical query coalesces committed watermarks. The interactive
default allows at most two automatic incremental starts per second,
spaced at least 500 ms apart. Configure this interval on the tab.
[One-shot scheduling](rpc-protocol.md) leaves idle queries asleep and
allows manual refresh, navigation and inspection immediately.

Keep the [retrieval ranges](viewer-navigation.md#materialized-ranges)
independent of table order. V0 demonstrates copying only newly committed
entries into a separate per-selection index. Interrupted provisional
data stays in the retrieval model. Retaining both copies costs 32 bytes
per committed match before capacity slack and bodies. The future viewport can draw from both
ranges by passing the visible IDs in presentation order to lookup.
Do not treat a missing slot as the end of a range.

V0.1 implements [two levels of body retention](viewer-prefetch.md)
under [ADR 0029](adr/0029-viewport-prefetch.md). Share a bounded LRU
within one continuous history. Each active tab also holds references
near its visible chronological rows. An inspection window may hold the
same immutable event independently. Keep text and bodies out of index
entries. Painting must never initiate any retrieval or block on RPC.
Read local cells and use the original timestamp with placeholders while
the controller resolves missing bodies. Key entries by `(database_id, ingestion_id)`.
Evicting a message leaves the event index intact. Connection management
must invalidate caches, indexes and continuations when a database is
replaced or continuity cannot be established. A path alone cannot prove
identity. On reconnect read both UUID and watermark. A different UUID
requires a fresh selection. A rewind or known restore also requires
invalidation. Backups can share the UUID even after independent writes,
so a matching UUID cannot establish continuity alone. See
[ADR 0022](adr/0022-persistent-database-identity.md).

Each retrieved event carries its attachment format and length. Request
content separately by ingestion ID and zero-based byte range. If retention
has removed the event, report that the requested content is unavailable.
The local executor finishes its read transaction before handing back data.

[ADR 0023](adr/0023-local-capnp-rpc.md) selects Cap’n Proto RPC for native
communication. [ADR 0024](adr/0024-client-owned-rpc-pages.md) defines
client-owned pages and streaming index delivery.

| Concept | Responsibility |
| --- | --- |
| Logical query result | All selected events under the query and execution context |
| Logical page | The requested number of matches, possibly spanning several chunks |
| Execution chunk | One owned sequence of ID and UTC pairs subject to a count limit |
| Event batch | One complete response to an ordered list, subject to position and data limits |
| Serialized response block | An independently serialized group of index entries |
| Transport framing | How bytes are carried and delimited |
| Display record | A viewer-owned C++ representation used for presentation |

A query page may contain multiple index blocks. Accept each into
owned storage as it arrives. Read each event from the separate complete
batch once, convert it into application-owned data and release the response. Strings, separately fetched attachment bytes and other retained fields
must remain valid after the receive buffer is released. Repeated random
access to that buffer is unnecessary. No step requires serializing the
entire result at once. Block boundaries cannot change event identity,
selection or pagination.

Keep a bounded window of display records around the visible region. Fetch
historical pages as needed and release records outside the useful window.
Use [stable viewport anchoring](#stable-viewport-anchoring) while browsing.
Leaving Follow Tail restores user-controlled navigation. [V0.1.1](viewer-prefetch.md#preview-and-settling) distinguishes dragging
from immediate jumps. The owner can preview timestamps without asking
for bodies, then activate the final position. The configurable 100 ms
quiet interval applies to rapid wheel and keyboard input only. See
[interaction timing](viewer-navigation.md#interaction-timing).
The Qt model, gesture handling and final
interaction tuning are open. The [native session and viewer](rpc-protocol.md#native-session-and-viewer)
define current cache limits, notification pacing and ownership.
