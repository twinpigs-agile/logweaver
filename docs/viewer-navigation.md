# Desktop viewer navigation

**Future design.** This document describes the agreed interaction model for
the [desktop viewer](viewer-design.md). W1 provides static WeaveQL analysis.
W2 adds [SQL generation](weaveql-sql-generation.md). The viewer, production
external network service and deployment remain future work. [N2](rpc-protocol.md) exercises local transport and tab continuity.
W3 provides [local query execution](weaveql-query-execution.md). The curve
parameters and horizontal control below are proposals for prototyping.
See the [textual language](weaveql-language.md) for executable syntax.

## Moving through a history of unknown size

A reader can open a page without knowing how many events match, where the
available history begins or how far the page is from the newest event.
Neither opening the view nor operating its scrollbar requires a full-result
`COUNT(*)` or loading the entire collection.

### One drag, one starting position

The relative scrollbar for unknown history rests at the center. Its
gesture differs from absolute movement within a known materialized range.
How to integrate this control with standard Qt scrolling remains open.
It measures a signed distance
in **events matching the primary query**. Thumb position conveys no fraction
of the total history. Ordinary wheel, keyboard and page navigation remain
available.

1. When a drag begins, capture the current event and its position in the
   viewport. Use this starting position for the entire gesture.
2. Drag up to request earlier events or down to request later events.
   Continuously update a tooltip with the requested distance, for example
   `+357 events` or `-12,450 events`. Holding the thumb still keeps the same
   target. Time spent holding it adds no distance.
3. Recompute every target from the captured start. Moving from +357 to
   +100 requests the event 100 places after the start. Returning to the
   center during the drag restores the original view.
4. On release, keep the resulting position and return the thumb to the
   center. This automatic reset starts no new movement.

The tooltip reports the **request**. The available history may end before
the requested destination. How to signal an unreachable target or a slow
lookup remains open.

### Proposed displacement curve

The agreed mapping is continuous, nonlinear and odd, so `f(-x) = -f(x)`.
Normalize the physical displacement of the thumb from center by the
available travel to the corresponding end. The top is −1, the center is
0 and the bottom is +1. Compute the continuous distance first, then round
symmetrically to a whole number of events.

```text
f(x) = a*x + b*x^7       -1 <= x <= 1
a = 100                  b = 99,900
```

Movement near the center is nearly linear with slope `a`. The seventh-power term
increases travel near the ends. The maximum requested magnitude per gesture
is `a + b`, initially 100,000 events. Keep both coefficients and the odd
exponent configurable during development.

| Fraction of travel from center | Up, earlier events | Down, later events |
| ---: | ---: | ---: |
| 10% | −10 | +10 |
| 25% | −31 | +31 |
| 50% | −830 | +830 |
| 75% | −13,410 | +13,410 |
| 100% | −100,000 | +100,000 |

For example, suppose the surviving matches in chronological order have IDs
101, 104 and 117. A move of two matching events from 101 reaches 117.
Retention can leave gaps and filters can skip existing rows. Adding two
to the ingestion ID cannot implement this gesture. Efficient large, exact
jumps through sparse matches remain an open execution problem.

## Three ways to locate an event

| Dimension | Role |
| --- | --- |
| Database ingestion order | [ADR 0007](adr/0007-database-local-event-ingestion-sequence.md) gives each arrival a deterministic `ingestion_id` within one database history. Use it for retrieval and continuation. |
| Original event time | WeaveQL `time` maps to `utc_ns`. Use it to locate an incident by occurrence time, even when delivery was delayed. |
| Presentation order | The future table orders all available entries by `(utc_ns, ingestion_id)` under [ADR 0027](adr/0027-event-index-timestamps.md). |

A proposed **horizontal time control** would let a reader move to a time
of interest and then use vertical scrolling to inspect nearby matching
events. A late arrival can have a recent ingestion position and an old
timestamp. The index supplies original time without a body lookup.
How to search chronologically across partial results and how to scale
the time control remain open. At the next update any page may insert
events anywhere. Assume no lateness cutoff. Preserve the inspected
event and its viewport offset where practical.

## Find an event without losing its neighbors

The primary WeaveQL predicate defines collection membership. A navigation
predicate finds the next or previous interesting event *inside* that
collection. For example, select one application's events for the last hour,
then use **Errors** to move between failures. The informational messages
before and after each failure remain in view. Ordinary scrolling still
moves through the application's full selection.

| Named navigation filter | Illustrative expression |
| --- | --- |
| Errors | `severity >= @error` |
| Warnings | `severity = @warning` |
| Navigation | `tag = 'Navigation'` |
| Timeouts | `message CONTAINS 'timeout'` |

Users should be able to create, edit, rename, delete and persist named
filters using fields such as host, process, severity or tag. Users can
assign keyboard shortcuts for forward and backward movement,
optionally highlight matches in color and import or export filter collections.

### Search and actions on the selected event

- Search text and move to the next or previous match.
- Jump to a timestamp, an original event identity `(storage_id, counter)`
  or a known ingestion position in the corresponding database history.
- Move in either direction to another event from the same process, the
  same thread or the same tag, or to another error from that process.
- Create a reusable navigation filter from selected event fields.
- Explicitly include or exclude selected field values in the **primary
  query** when the intention is to change which events appear.

The last action changes collection membership. Creating or using a
navigation filter leaves the primary query intact. The precise scope of
“same process” and “same thread” across hosts, restarts and reused numeric
IDs needs definition before implementation.

## Clipboard time navigation

**Accepted for the future GUI.** [Time commands](viewer-interaction.md#time-commands)
use ordinary clipboard text between tabs, top-level windows, independent
processes, servers, databases and compatible external applications.
Each transfer is explicit and one-time. There is no need for viewer
discovery, dedicated IPC, automatic synchronization or a persistent link.

### Exact occurrence time

**Copy Time** reads the original `utc_ns` in the lightweight
`EventIndexEntry` (`time.ns` in C++). It never needs a body. Ignore
ingestion or reception time, monotonic and current clocks and rounded
display text. Write ISO 8601 UTC with a trailing `Z` and exactly nine
fractional digits, for example `2027-01-02T10:35:17.123456789Z`.
Locale, display precision, display offset and query offset have no effect.

**Go to Time from Clipboard** and **Go to Time...** accept this form.
Plan to accept compatible ISO 8601 timestamps with explicit numeric UTC
offsets and zero to nine fractional digits. Pad shorter fractions on the
right. Convert to absolute signed Unix nanoseconds using checked integer
calendar and offset arithmetic. Validate the final instant without
overflowing intermediate products, including before the epoch. Never
guess a missing zone, silently round excess digits or fall back to the
query offset. Report invalid or unsupported input and leave position,
Follow Tail and history untouched.

### Nearest materialized event

1. Send the validated instant and current view generation to the worker.
   In the [chronological index](viewer-index.md) find the first key at or
   above `(target_utc_ns, 0)` by binary search. Zero is a search boundary
   below every valid positive ingestion ID. This costs O(log N) for N
   materialized entries.
2. On an exact time match take that first row, hence the lowest ingestion ID.
   Otherwise compare the immediately preceding row with the lower-bound
   row. Prefer the earlier event at equal distance. Use the sole neighbor
   at either end. With no rows, report that no event is materialized and
   keep the previous position.
3. Compare distances across the full signed 64-bit domain. For example,
   map each signed timestamp to its unsigned 64-bit representation with
   the high bit flipped. The mapping preserves order. Subtract the lower
   mapped value from the higher one for each gap. Even the full span fits
   an unsigned 64-bit difference. Avoid signed subtraction followed by
   absolute value.
4. On a current successful result save the previous position for Back,
   suspend Follow Tail, select the target and center it vertically as
   boundaries permit. Use `Motion::jump` to request visible misses immediately
   without rapid settlement or automatic refresh pacing. Reject stale
   placement after newer navigation, query replacement or continuity loss.

Preserve the destination's main WeaveQL query, bindings, navigation
predicates, original execution context, historical watermark, database
identity and column layout. Never expand the query's time range or change
its filtering conditions. A valid timestamp outside the materialized
extent leads to the nearest available edge.

**Scope of the result.** A nearest loaded event can be far from the true
nearest match when history is incomplete. Indicate that limitation.
Additional explicit loading or a dedicated chronological search may be
useful later. Global search remains open. This decision changes no SQL
pagination, RPC method or database index.

### Future time navigation checks

| Exercise | Expected result |
| --- | --- |
| Copy an unloaded event under different locales, display offsets and rounded precisions | Identical nine-digit UTC text. One nanosecond before the epoch copies as `1969-12-31T23:59:59.999999999Z`. |
| Transfer between tabs, windows and processes using different servers and databases | Navigate within each destination context with no shared identity or continued synchronization. |
| Paste `2027-01-02T11:35:17.123456789+01:00` or enter the equivalent canonical example | Select the same instant. A fraction of `.12` denotes 120,000,000 ns. |
| Match several equal timestamps | Select the first chronological entry with that time. |
| Request 6 ns and 7 ns between 4 ns and 8 ns | Choose 4 ns on the tie and 8 ns for the closer match. |
| Search near both signed limits or outside a partially loaded range | Compare safely, select the nearest known edge if outside and indicate incomplete coverage. |
| Paste malformed text, a time without a zone or an unrepresentable instant | Show feedback without moving. Correct it in the editable dialog. |
| Jump while following, then use Back | Explicit navigation wins immediately and Back restores the saved position under the usual continuity rules. |

## Returning to a previous view

Browser-style **Back** and **Forward** restore earlier navigation contexts.
For example, after jumping from a failure to a different process, Back
should put the original failure at its former on-screen position. The
client keeps enough state to restore the view even after cache eviction.

- The [database UUID](adr/0022-persistent-database-identity.md), continuous history, primary query, original `$NOW`, bound inputs and fixed UTC offset in minutes.
- The original historical ingestion watermark and relevant retrieval position.
- The selected event's identity and the [viewport anchor](#restoring-the-viewport), which may be different events.
- The relevant navigation filter state, including the condition used for the jump.

Users can name bookmarks and persist them across viewer restarts. A
bookmark identifies a position in context. [Retention](../openspec/specs/event-retention/spec.md)
may remove an event even below a saved watermark. How to reopen a bookmark with a missing target, changed
history or edited filter remains open. A different event must never silently assume the saved identity.

## Materialized ranges

[ADR 0026](adr/0026-viewer-selections-and-cache.md) keeps historical and
incremental positions independent. The headless Tab exposes committed counts
and accepted provisional suffixes for both. Only committed rows enter the
chronological index and the future table's materialized count. The historical gap is a
boundary with unknown cardinality. Never count or estimate its matches
by subtracting IDs.

| Retrieval | Headless traversal in increasing ingestion order |
| --- | --- |
| History ascending with more pages | Known history, unresolved gap, known arrivals |
| History descending from H | Older history still available at the left edge, reversed historical array, known arrivals |
| History exhausted | Historical range followed directly by arrivals |

A descending request starts at the newer historical edge. Even a sparse
first page is adjacent to arrivals in selection order. Earlier pages
extend the older edge. A row offset in the historical array can change.
Binary search by ingestion ID locates an entry within a retrieval
range. Its position there is independent of its future
[chronological presentation](viewer-design.md#chronological-presentation).
Closing an ascending retrieval gap requires no array merge.

## Sliding cache and live arrivals

Within the [V0 index](viewer-index.md), map relative movement to
logical presentation rows. Retrieval array positions stay separate. Crossing the known region requires more index
pages. Never add a displacement to an ingestion ID. Navigation filters
return ID and UTC pairs in the original context. Resolve visible hits and neighboring
positions with bounded get_events batches. Ignore stale viewport replies
after a move. A missing position can be pruned while preserving the anchor
by identity. See [index ownership and invalidation](viewer-design.md#ownership-from-delivery-to-display).

Pass the same event cache to tabs sharing a verified database history.
The [viewport controller](viewer-prefetch.md) reconciles stable keys after
anchor restoration. [Preview](viewer-prefetch.md#preview-and-settling)
throughout a scrollbar drag, even when the pointer pauses. On release
activate the latest position immediately. A future horizontal time control
can use the same gesture. Explicit jumps to a search result or bookmark
fetch visible misses immediately. Suspend inactive tabs.
Painting only reads local state and must never initiate an RPC or wait
for one, including while a visible body is missing.

For the single-result Tab lookup API, capture the ordered IDs.
The newest request is authoritative.
Check the returned viewport's `current()` immediately before using it.
A later index block leaves this request valid. A late response to a
previous move must not redraw the table or evict the current results.
An inspection window can keep its own event alive after eviction.

### Interaction timing

[ADR 0030](adr/0030-viewport-preview.md) is accepted. The future GUI
sends desired positions without waiting for content. Use the current
[headless motion contract](viewer-prefetch.md#preview-and-settling)
on the worker. Use `Motion::still` for settled viewing, `Motion::preview`
throughout a drag, `Motion::rapid` for continuous fast movement,
`Motion::jump` for visible-only jumps and `Motion::materialize` for
index or geometry changes that preserve the gesture.

| Intent supplied by the caller | Body retrieval |
| --- | --- |
| Initial display, ordinary slow scrolling | Immediately, with ordinary prefetch |
| Rapid continuous wheel or keyboard movement | Cache-only preview until 100 ms after the last movement by default, configurable |
| Held scrollbar, including intermediate pauses | Cache-only preview until release, then immediate normal loading |
| Explicit search hit or bookmark | Immediate jump, visible only |
| Explicit inspection | Look up the requested event immediately outside painting |
| Automatic Follow Tail | Immediately after updating the index and resolving the newest edge |
| Historical or incremental materialization during navigation | Restore the anchor, update the range and preserve the interaction and deadline |

The caller classifies the gesture. Immediate demand means no intentional
delay. Delivery still depends on worker availability and RPC latency. Resizing a preview or receiving a
database batch does not count as new input. Arm at most one monotonic
deadline for rapid movement. Leave the independent 500 ms automatic
incremental scheduler running. Ongoing commits must not starve the
final body request. Database notification, automatic selection,
committed index materialization, desired position, body lookup,
speculative prefetch and painting progress independently. Keep the
symmetric two-screen prefetch on each side by default. The [loopback
measurements](viewer-navigation-latency.md#interpretation-and-guidance)
compare short synthetic traces without GUI rendering or real remote
conditions. Revisit direction bias, thresholds and neighborhood size
with actual workloads.

## Restoring the viewport

Apply these rules to the future graphical table whenever an update can
change the order of visible events.

1. **Capture the reference.** Use the selected event if any part of its
   row is visible. Otherwise use the row at the vertical center of the
   visible table area. Leave an off-screen selection in place. Capture
   the database UUID, `ingestion_id`, original `utc_ns` and vertical pixel
   coordinate of the row's top relative to the viewport. A partially
   hidden first row can have a negative coordinate. A timestamp, row
   number, array index, scrollbar position or distance from either end
   cannot identify the anchor on its own.
2. **Apply the update.** Incorporate additional history, incremental
   pages, late events, resolved gaps and recovered or continued selections
   into `(utc_ns, ingestion_id)` order over the available entries. Use the
   existing configurable refresh policy, initially 500 ms for automatic
   incremental starts. Include older events at the next update regardless
   of lateness, without waiting for manual refresh.
3. **Find the same event.** Check database continuity before looking up
   the event. V0 finds the complete key by binary search within one
   partition under [ADR 0028](adr/0028-chronological-presentation-index.md).
   It rejects anchors from other selections, including a reset with
   the same UUID. Preserve selection by identity independently of rows.
4. **Restore the view.** Scroll until the anchor returns to its saved
   vertical pixel coordinate. Rebuild the surrounding rows in their new
   chronological order. Resolve visible bodies lazily through the shared
   cache and existing viewport requests. Each event occupies one
   [fixed-height row](viewer-design.md#event-table-and-inspection).

**Asynchronous restoration.** Capture the visible key from a compatible
snapshot and tag the request with the source presentation revision and
current viewport demand generation. The worker resolves against the
updated index. Apply placement only to the same history, query and
receiver, with the expected new presentation and still-current demand.
Every newer explicit navigation supersedes pending restoration. If a key
is unavailable, retain the desired position and request current data
instead of waiting or borrowing an unrelated identity. See the
[delivery model](viewer-architecture.md#asynchronous-delivery).

For example, if a selected row begins 7 pixels above the viewport and
three 20-pixel rows arrive before it, increasing the scroll offset by
60 pixels keeps its top at −7 pixels.

### Exceptions

- **Follow Tail** keeps the newest chronological edge at the bottom.
  Insert late arrivals at their proper positions even when they are older
  than every visible row. Browsing history suspends following. A direct
  **Jump to latest** action returns to the newest edge.
- **Anchor removal** after retention or another change uses the first
  surviving chronological successor, or the predecessor at the end. Use the saved
  coordinate where possible. The replacement does not inherit the removed
  event's identity. An empty result has no anchor.
- **Viewport boundaries** can prevent exact placement. Clamp the scroll
  offset to the available range.
- **Lost continuity** invalidates the saved anchor. Never reuse an ingestion
  ID across unrelated histories, even when its value and timestamp match.
  Reuse after reconnect requires verified continuity under
  [ADR 0022](adr/0022-persistent-database-identity.md).

### Future viewport verification

These are future graphical checks alongside the [acceptance matrix](viewer-architecture.md#future-graphical-acceptance).
V0 implements headless lookup and placement only.

| Update or condition | Expected observation |
| --- | --- |
| Insert above the viewport | The anchor keeps its pixel position, including partial clipping. |
| Insert below the viewport | The visible rows stay in place while the available range grows. |
| Insert immediately before the visible selection | Its new predecessor appears above it and the selection stays at the same height. |
| Insert immediately after the visible selection | Its new successor appears below it and the selection stays at the same height. |
| Several events share a timestamp | Order ties by ingestion ID and restore the exact anchored ID. |
| A historical gap fills around the anchor | Both sides show the new neighbors at the next update without moving the anchor. |
| The selected event is off screen | The center event stays fixed and the selection remains off screen unless the new layout makes it visible. |
| Retention removes the anchor | The successor, or the predecessor at the end, takes the anchor position where possible. |
| Follow Tail receives an older event | The event enters at its proper time and the newest edge remains at the bottom. |
| Reconnect to a continuous database and resume interrupted pages | The same anchor and pixel offset survive the new rows. |
| Replace the database with one reusing the ID | Discard the saved anchor before positioning the new result. |
| The desired position exceeds a scroll boundary | The viewport stops at the first or last valid offset. |
| A multiline body arrives after the index | Row height stays fixed and the full text is available on hover and in inspection windows. |

### Concurrent navigation

Historical pagination and incremental retrieval can run concurrently.
The client owns [both continuation contexts](viewer-design.md#two-independent-ways-to-continue).
Advancing an incremental watermark leaves the original history watermark,
execution timestamp and historical position intact. All later intervals reuse that same timestamp. Suspending automatic
scrolling need not suspend receipt of new events.

## Delivery and display have independent sizes

| Quantity | What it controls |
| --- | --- |
| Logical query page size | The number of matches requested before a continuation is needed |
| Index chunk | Count per execute call, independent of page and block sizes |
| Event request | All ordered positions in one response, subject to count and data budgets |
| Transport serialization block size | How much data is serialized and delivered together |
| Viewer cache capacity | The number and memory footprint of display records retained locally |

One page may span multiple independently serialized blocks. The server
sends each block as entries become available. The viewer owns the entries
after decoding and can release each block. Retained strings and separately fetched attachment bytes must remain valid.
Block boundaries affect neither pagination nor event identity. The display
model is independent of the serialization library. V0 supplies headless ordering and anchor lookup.

## WeaveQL integration

[ADR 0008](adr/0008-event-oriented-weaveql-query-model.md) and the current
[query scopes](../openspec/specs/weaveql-queries/spec.md) assign the
mandatory lower time bound to the primary program. A navigation condition
inherits that program's temporal scope and execution context. It needs no
independent lower bound. A time comparison in a navigation filter can
restrict the search for a target, but cannot redefine the primary history.

W2 and W3 support directional search in ingestion order. Such a hit
can be far from the next chronological match. How to find that match
across loaded and unloaded entries remains a future viewer decision.

1. **Analyze a reusable event predicate.** Use the existing
   [IR](../openspec/specs/weaveql-ir/spec.md), [event types](../openspec/specs/weaveql-types/spec.md)
   and [operations](../openspec/specs/weaveql-operations/spec.md). Check for
   a scalar Boolean expression in the primary event context. Keep its
   analysis separate from [mandatory time extraction](../openspec/specs/weaveql-analysis/spec.md).
2. **Generate a directional search.** Combine the primary selection and
   the additional predicate to find a target strictly before or after the
   current ingestion position. Preserve the historical watermark, original `$NOW`
   and fixed UTC offset for the search and any subqueries. Fetch surrounding records with the
   primary selection alone.
3. **Resolve and restore positions.** Support seeking by time, identity
   and database position, and define behavior for missing targets.
   Equal timestamps use the ingestion ID as the tie-breaker. Investigate exact movement by a count of matching records without
   counting or materializing the whole result.

[ADR 0011](adr/0011-weaveql-sql-generation.md) keeps continuation state
with the caller. W2 provides no graphical control or persistent session.
