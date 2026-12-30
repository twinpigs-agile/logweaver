# ADR 0002 — Client failure isolation

- **Date** 2026-12-30
- **Status** Accepted

## Context

LogWeaver writes records into a bounded, locally mapped circular buffer.
An application interruption or unexpected power loss can leave a reservation
without a complete record, or leave the recorded count, endpoints and links
in disagreement. The next logging call may encounter that state while the
application is doing unrelated work. The project author approved this
decision during Phase 2 to keep that work running.

### Environmental assumptions

The caller supplies valid API arguments and observes the documented lifetime
and synchronization rules. The existing storage interface supplies an
accessible mapping of known capacity and stable extent in the application's
own address space. All buffer accesses discussed here concern only the
designated LogWeaver region within that mapping. Its contents may be
inconsistent even when the mapping itself is valid.

## Decision

Application stability takes precedence over logging availability and
performance. Under these assumptions the client must complete each logging
or buffer-management operation correctly or return an appropriate error
status to its caller. The application must be able to continue in either case.

- Before using stored offsets, lengths, indices or record boundaries, check
  them against the available extent wherever needed to keep every read and
  write within the designated buffer. A record must fit before its fields
  or links can be used to access further bytes.
- Every procedure that restores consistency must finish within finite bounds,
  including scans and retries over incomplete records. If consistent state
  cannot be restored within those bounds, report failure.
- Diagnostics must preserve the application's ability to continue, even when
  reporting itself fails. Losing an individual message is acceptable when
  necessary to preserve application stability.

## Alternatives considered

The author ruled out prioritizing logging availability or write speed over
application stability. Further recovery attempts might save a message at
the cost of delaying the caller indefinitely. Omitting necessary bounds
checks might reduce latency at the cost of relying on incomplete metadata.

## Consequences

The caller can handle a failed operation and continue its own work. Some
messages may be lost and logging may remain unavailable after a failed
repair. Successful insertion still acknowledges local recording only.
Bounds checks add work, but an append can check the records it depends on
without scanning the entire ring.

Acceptance establishes the requirement. The [Phase 2 reliability audit](../reliability-audit.md)
records what the implementation and functional unit tests currently demonstrate.

## Related decisions and specifications

- [ADR 0001](0001-tolerate-event-identity-collisions.md) covers collisions during collection. This decision concerns the local client.
- [Logging client](../../openspec/specs/logging-client/spec.md) and [storage synchronization](../../openspec/specs/storage-synchronization/spec.md)
- [Event records](../../openspec/specs/event-records/spec.md), [ring storage](../../openspec/specs/ring-storage/spec.md) and [ring reading](../../openspec/specs/ring-reading/spec.md)
- [Event insertion](../../openspec/specs/event-insertion/spec.md) and [storage recovery](../../openspec/specs/storage-recovery/spec.md)
