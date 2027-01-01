# ADR 0019 — Preservation of original event UTC offsets

- **Date** 2027-01-01
- **Status** Accepted
- **Superseded by** [ADR 0021](0021-sqlite-event-layout.md) in part, for the SQLite version only.

## Context

The project author approved this W4 extension, daemon maintenance and initial
population at storage creation or open. Hosts may have different clocks and
seasonal rules. A viewer or collector cannot infer an earlier source offset
from its own settings. Logging latency must remain predictable even after
long inactivity.

## Decision

Use the source computer's system timezone. Application-specific overrides
are outside this model. Prepare a fixed three-interval UTC schedule during
explicit or lazy first-write storage initialization and maintain it on the daemon application thread.
Compute calendar data outside the storage mutex. Under existing ownership
publish one independently checksummed block per storage. An initializer
must retain concurrent valid coverage. No extra synchronization or timer
belongs to a client.

On each ordinary write select by the original absolute nanosecond timestamp
inside the checked half-open intervals. Use signed minutes east of UTC
(−1439 through +1439). Missing, expired or inconsistent metadata yields
−32768. Never wait, convert, refresh or report a miss on this path.
Append two signed bytes to the CRC-covered event header in v8. Preserve
the offset through collection as a nullable SQLite v4 INTEGER with NULL
for unknown. Follow [ADR 0010](0010-pre-release-persistent-format-compatibility-policy.md)
for incompatible files. Keep public logging signatures and prior field widths.

Extend [ADR 0015](0015-fixed-utc-offsets-for-weaveql-calendar-operations.md).
Keep time and mandatory scope absolute. Project time using the caller's fixed
offset and local_time using the event's stored utc_offset. Missing metadata
makes both new fields NULL. Ingestion order remains independent.

## Alternatives considered

A zone name needs historical rules. Storing a second timestamp duplicates
data. Per-write or per-thread discovery can stall a writer on a cache miss.
A client background thread complicates lifecycle and fork behavior.

## Consequences

The event grows by two bytes and the collection by 44. Existing clients
must use a compatible storage version. Scheduled transitions use second
boundaries. Manual configuration changes can lag until the next maintenance
check and OS recognition. Without the daemon, initialized coverage ages out
and events still persist. See [schedule behavior and assumptions](../source-offsets.md).

## Related decisions and specifications

- [Failure isolation](0002-client-failure-isolation.md) and [diagnostic delivery](0004-local-client-diagnostics.md)
- [Records](../../openspec/specs/event-records/spec.md), [persistence](../../openspec/specs/sqlite-persistence/spec.md)
  and [query fields](../../openspec/specs/weaveql-types/spec.md)
