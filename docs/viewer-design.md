# LogWeaver desktop viewer

**Future design.** This document describes how the viewer should behave.
W1 provides an in-memory query representation and static analysis. The desktop
application, text grammar, query execution and delivery protocol remain future
work. Examples show intended expressions. They cannot yet be entered and run.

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
`$NOW`. Main and nested selections see only history through H. A forward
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
late arrivals. How to refresh runtime values between successive intervals,
detect a change of database history and encode continuations remains open.

## Search without losing context

The **main predicate** defines the history being viewed. A **navigation
predicate** finds a position inside that history. For example, a reader
can move between events matching `severity >= @error` and still see nearby
info and debug events. [ADR 0009](adr/0009-ascending-severity-codes.md)
defines that severity ordering.

Support searching forward and backward, moving to the next or previous
match, jumping to a time and locating a known event or database position.
Let users edit and reuse navigation conditions involving severity, process,
host, tag or other exposed fields. Reuse WeaveQL expression semantics.
The treatment of multiple events at a requested time and of expired
navigation targets needs prototyping.

## Relative movement through an unknown history

The viewer may know neither the total match count nor the first available
event. It should start displaying a page without counting all matches.
A scrollbar should request movement relative to the current position.
Its signed displacement x is a fraction of available control travel.
A half-travel gesture has no fixed relationship to the fraction of history
already read.

Small movements should step precisely through nearby records. Large
movements should cover substantially more ground, with symmetric behavior
in both directions. An initial candidate is an odd polynomial.

```text
-1 <= x <= 1
delta_records = round(A * x + B * x^3)
```

A sets sensitivity near the center. B increases the contribution of large
displacements. The result is a signed distance in **matching events**.
Adding that number to an ingestion position would count gaps and unrelated
events. The strategy for large jumps, coefficients, other odd powers,
interaction details and visual feedback remain open for measurement.

## Ownership from delivery to display

A binary application protocol is preferred. Cap'n Proto is a serialization
candidate. Neither serialization nor transport has been selected.

| Concept | Responsibility |
| --- | --- |
| Logical query result | All selected events under the query and execution context |
| Delivery page | A bounded portion with continuation information |
| Serialized response block | An independently serialized group of events |
| Transport framing | How bytes are carried and delimited |
| Display record | A viewer-owned C++ representation used for presentation |

A single response, even for one page, may contain multiple blocks. Process
each block as it arrives. Read each serialized event normally once, convert
it into application-owned C++ data, release the block when finished and
continue with the next. Strings, attachment data and other retained fields
must remain valid after the receive buffer is released. Repeated random
access to that buffer is unnecessary. No step requires serializing the
entire result at once. Block boundaries cannot change event identity,
selection or pagination.

Keep a bounded window of display records around the visible region. Fetch
historical pages as needed and release records outside the useful window.
While inspecting older events, anchor the current position and signal new
arrivals without moving it. In explicit **follow-tail** mode the visible
window can advance to the newest events. Leaving that mode restores
user-controlled navigation. The cache policy, prefetch strategy, block
sizes, Qt model, exact C++ interfaces and wire representation are open.
