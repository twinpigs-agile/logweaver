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

The vertical scrollbar rests at the center. It measures a signed distance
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

For example, suppose the surviving matches in ingestion order have IDs
101, 104 and 117. A move of two matching events from 101 reaches 117.
Retention can leave gaps and filters can skip existing rows. Adding two
to the ingestion ID cannot implement this gesture. Efficient large, exact
jumps through sparse matches remain an open execution problem.

## Three ways to locate an event

| Dimension | Role |
| --- | --- |
| Database ingestion order | [ADR 0007](adr/0007-database-local-event-ingestion-sequence.md) gives each arrival a deterministic `ingestion_id` within one database history. Use it for retrieval and continuation. |
| Original event time | WeaveQL `time` maps to `utc_ns`. Use it to locate an incident by occurrence time, even when delivery was delayed. |
| Presentation order | The viewer chooses how to place and identify late arrivals while keeping the inspected event visually stable. |

A proposed **horizontal time control** would let a reader move to a time
of interest and then use vertical scrolling to inspect nearby matching
events. A late arrival can have a recent ingestion position and an old
timestamp. A jump by time therefore needs an event lookup. The time scale,
handling of ties and placement of late arrivals remain open.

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

## Returning to a previous view

Browser-style **Back** and **Forward** restore earlier navigation contexts.
For example, after jumping from a failure to a different process, Back
should put the original failure at its former on-screen position. The
client keeps enough state to restore the view even after cache eviction.

- The [database UUID](adr/0022-persistent-database-identity.md), continuous history, primary query, original `$NOW`, bound inputs and fixed UTC offset in minutes.
- The original historical ingestion watermark and relevant retrieval position.
- The selected event's original identity and its offset within the viewport.
- The relevant navigation filter state, including the condition used for the jump.

Users can name bookmarks and persist them across viewer restarts. A
bookmark identifies a position in context. [Retention](../openspec/specs/event-retention/spec.md)
may remove an event even below a saved watermark. How to handle a missing
target, a changed database history or a subsequently edited filter remains
open. A different event must never silently assume the saved identity.

## Sliding cache and live arrivals

Within a materialized ID array, map a relative displacement directly to
an array position. Crossing the known region requires more identifier
pages. Never add a displacement to an ingestion ID. Navigation filters
return IDs in the original context. Resolve visible hits and neighboring
positions with independent get_events calls. Ignore stale viewport replies
after a move. A missing position can be pruned while preserving the anchor
by identity. See [index ownership and invalidation](viewer-design.md#ownership-from-delivery-to-display).

Keep a bounded window of viewer-owned records around the visible region.
Limit both record count and memory use because two equally long pages
can have very different payload sizes. Fetch earlier and later records
asynchronously and release records outside the useful window.

Preserve the visible anchor by event identity and viewport offset. If the
reader is inspecting the third visible row, prepending an older page and
evicting records at the far end should leave that event on the third row.
A local array index alone cannot preserve this position.

**Follow Tail** is optional. While active, keep the end of the displayed
sequence in view as new events arrive. Navigating into history suspends
automatic movement. The viewer can indicate that new events are available
without moving the reader. Provide a direct **Jump to latest** action.

Historical pagination and incremental retrieval can run concurrently.
The client owns [both continuation contexts](viewer-design.md#two-independent-ways-to-continue).
Advancing an incremental watermark leaves the original history watermark,
execution timestamp and historical position intact. All later intervals reuse that same timestamp. Suspending automatic
scrolling need not suspend receipt of new events.

## Delivery and display have independent sizes

| Quantity | What it controls |
| --- | --- |
| Logical query page size | The number of matches requested before a continuation is needed |
| Identifier chunk | Count per execute call, independent of page and block sizes |
| Event request | All ordered positions in one response, subject to count and data budgets |
| Transport serialization block size | How much data is serialized and delivered together |
| Viewer cache capacity | The number and memory footprint of display records retained locally |

One response may span multiple independently serialized blocks. The server
should be able to send each block as rows become available. The viewer
converts events into its own visualization structures and can release a
block after conversion. Retained strings and separately fetched attachment bytes must remain valid.
Block boundaries affect neither pagination nor event identity. The display
model is independent of the serialization library. The format remains open.

## WeaveQL integration

[ADR 0008](adr/0008-event-oriented-weaveql-query-model.md) and the current
[query scopes](../openspec/specs/weaveql-queries/spec.md) assign the
mandatory lower time bound to the primary program. A navigation condition
inherits that program's temporal scope and execution context. It needs no
independent lower bound. A time comparison in a navigation filter can
restrict the search for a target, but cannot redefine the primary history.

W2 compiles the first two steps and W3 executes them locally. Restoring a view remains future work.

1. **Analyze a reusable event predicate.** Use the existing
   [IR](../openspec/specs/weaveql-ir/spec.md), [event types](../openspec/specs/weaveql-types/spec.md)
   and [operations](../openspec/specs/weaveql-operations/spec.md). Check for
   a scalar Boolean expression in the primary event context. Keep its
   analysis separate from [mandatory time extraction](../openspec/specs/weaveql-analysis/spec.md).
2. **Generate a directional search.** Combine the primary selection and
   the additional predicate to find a target strictly before or after the
   current position. Preserve the historical watermark, original `$NOW`
   and fixed UTC offset for the search and any subqueries. Fetch surrounding records with the
   primary selection alone.
3. **Resolve and restore positions.** Support seeking by time, identity
   and database position, and define behavior for missing targets and
   ties. Investigate exact movement by a count of matching records without
   counting or materializing the whole result.

[ADR 0011](adr/0011-weaveql-sql-generation.md) keeps continuation state
with the caller. W2 provides no graphical control or persistent session.
