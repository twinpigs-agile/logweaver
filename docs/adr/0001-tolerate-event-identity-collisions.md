# ADR 0001 — Tolerate incoming event identity collisions

- **Date** 2026-12-30
- **Status** Accepted

## Context

SQLite can commit events before the corresponding mapped writes reach disk.
After power loss, a writer may see an older valid counter and reuse an identity
before collection resumes. Stopping on the first differing CRC blocks later
events from all rings even after counter reconciliation.

## Decision

- Individual events may be lost after unexpected power failure.
- Preserve existing persisted history.
- Diagnose incoming identity collisions.
- Continue collection when an incoming identity collides.
- Allow subsequent valid events to reach persistent storage.
- Keep synchronous database access and per-event filesystem flushing off the
  normal logging path.

These principles govern conflicts between incoming data and durable history.
They give no authority to choose between contradictory durable records.
The summary format, reconciliation scan and checkpoint implementation are
implementation choices that can evolve independently of this policy.

## Alternatives considered

- Stopping synchronization preserves evidence for manual inspection but
  blocks independent rings and subsequent events.
- Overwriting the old row sacrifices committed history.
- Consulting SQLite on each write couples applications to database availability
  and adds latency.

## Consequences

A committed identity can displace a newer observation. Operators need a
diagnostic to explain the loss. Retention can remove the last evidence needed
to distinguish a collision from a retry. Counter reconciliation reduces future
reuse but cannot reconstruct lost observations or guarantee power-loss durability.
If expiration and checkpoint advancement remove the last durable CRC,
restarting collection can also lose the temporary evidence of a collision.

## Related decisions and specifications

- [Event collection](../../openspec/specs/event-collection/spec.md)
- [SQLite persistence](../../openspec/specs/sqlite-persistence/spec.md)
- [Daemon hosting](../../openspec/specs/daemon-hosting/spec.md)
