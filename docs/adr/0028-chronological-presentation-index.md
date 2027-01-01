# ADR 0028 — Bidirectional vector-based chronological presentation index

- **Date** 2027-01-02
- **Status** Accepted

## Context

The architect selected two contiguous vectors for V0. A reader may
request progressively older pages while new events arrive. Occurrence
time can differ arbitrarily from ingestion order. The table needs fast
row access, including around the inspected event.

## Decision

Each logical selection in one established database history owns a
presentation index. The first nonempty batch of distinct chronological
keys fixes a pivot at sorted position count / 2. Store lesser keys in
descending order and all others ascending. Read the first vector
backwards then the second forwards. Deletion never changes the pivot.
Clear or reset starts a fresh partition.

Order by signed original UTC nanoseconds and then ingestion ID. Sort
each batch once if necessary, suppress repeated keys and merge each
part backwards after reserving both capacities. The retrieval owner
guarantees immutable times, continuity and disjoint accepted ranges.
V0 presents committed batches. The retrieval owner alone tracks gaps,
continuations and acknowledgments.

Resolve anchors by complete key within a continuous selection. After
removal choose the next surviving event, or the preceding one at the
end. Follow Tail instead tracks the newest chronological edge.

## Alternatives considered

A single sorted vector makes every prepend linear. Per-event tree nodes
add allocations and complicate row indexing. A blocked index might limit
movement on large interleaved updates, at the cost of more metadata and
more complex searches.

## Consequences

Row access is constant time and key lookup logarithmic. Ordered outward
extension costs amortized linear time in the batch. Interior updates
can move an entire partition and growth can relocate both. A fixed
pivot may leave almost all events on one side. Each entry occupies 16
bytes before spare capacity. Retaining the retrieval arrays doubles the
logical cost. Benchmarks inform future integration choices.

## Related decisions and specifications

- [Event index](0027-event-index-timestamps.md), [independent ranges](0026-viewer-selections-and-cache.md) and [database identity](0022-persistent-database-identity.md)
- [Presentation](../../openspec/specs/viewer-presentation/spec.md) and [measurements](../viewer-index.md)
