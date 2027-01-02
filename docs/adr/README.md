# Architecture decision records

An ADR records one significant choice, the context in which it was made and
its consequences. [OpenSpec specifications](../../openspec/specs/) describe
the behavior the system must provide. Link the two where they overlap.

## Decision index

[Retrospective candidates](candidates.md) are
research notes and carry no decision status.

| ID | Date | Title and link | Status |
| --- | --- | --- | --- |
| 0001 | 2026-12-30 | [Tolerate incoming event identity collisions](0001-tolerate-event-identity-collisions.md) | Accepted |
| 0002 | 2026-12-30 | [Client failure isolation](0002-client-failure-isolation.md) | Accepted |
| 0003 | 2026-12-30 | [Supported memory model](0003-supported-memory-model.md) | Accepted |
| 0004 | 2026-12-30 | [Local client diagnostics](0004-local-client-diagnostics.md) | Accepted |
| 0005 | 2026-12-30 | [Standalone daemon diagnostic delivery](0005-standalone-daemon-diagnostic-delivery.md) | Accepted |
| 0006 | 2026-12-31 | [Database-local ingestion batch identifiers](0006-database-local-ingestion-batch-identifiers.md) | Superseded |
| 0007 | 2026-12-31 | [Database-local event ingestion sequence](0007-database-local-event-ingestion-sequence.md) | Accepted |
| 0008 | 2026-12-31 | [Event-oriented WeaveQL query model](0008-event-oriented-weaveql-query-model.md) | Accepted |
| 0009 | 2026-12-31 | [Ascending severity codes](0009-ascending-severity-codes.md) | Accepted |
| 0010 | 2026-12-31 | [Pre-release persistent format compatibility policy](0010-pre-release-persistent-format-compatibility-policy.md) | Accepted |
| 0011 | 2026-12-31 | [WeaveQL SQL generation](0011-weaveql-sql-generation.md) | Accepted |
| 0012 | 2026-12-31 | [Exact mixed numeric comparisons](0012-exact-mixed-numeric-comparisons.md) | Accepted |
| 0013 | 2026-12-31 | [Pull-based WeaveQL execution](0013-pull-based-weaveql-execution.md) | Accepted |
| 0014 | 2027-01-01 | [Calendar types and timezone-aware temporal comparisons](0014-calendar-types-and-timezone-aware-temporal-comparisons.md) | Accepted |
| 0015 | 2027-01-01 | [Fixed UTC offsets for WeaveQL calendar operations](0015-fixed-utc-offsets-for-weaveql-calendar-operations.md) | Accepted |
| 0016 | 2027-01-01 | [Typed external execution parameters](0016-typed-external-execution-parameters.md) | Accepted |
| 0017 | 2027-01-01 | [Textual WeaveQL grammar and parser architecture](0017-textual-weaveql-grammar-and-parser-architecture.md) | Accepted |
| 0018 | 2027-01-01 | [Backend-native case-insensitive text comparison](0018-backend-native-case-insensitive-text-comparison.md) | Accepted |
| 0019 | 2027-01-01 | [Preservation of original event UTC offsets](0019-preservation-of-original-event-utc-offsets.md) | Accepted |
| 0020 | 2027-01-01 | [Identifier-only query results and on-demand event retrieval](0020-identifier-only-query-results-and-on-demand-event-retrieval.md) | Accepted |
| 0021 | 2027-01-01 | [SQLite event layout and query indexes](0021-sqlite-event-layout.md) | Accepted |
| 0022 | 2027-01-01 | [Persistent database identity and query continuation](0022-persistent-database-identity.md) | Accepted |
| 0023 | 2027-01-01 | [Local Cap’n Proto RPC](0023-local-capnp-rpc.md) | Accepted |
| 0024 | 2027-01-01 | [Client-owned RPC pages](0024-client-owned-rpc-pages.md) | Accepted |
| 0025 | 2027-01-01 | [Single-process daemon with isolated ingestion and query execution responsibilities](0025-single-process-daemon.md) | Accepted |
| 0026 | 2027-01-01 | [Independent viewer selections and shared event bodies](0026-viewer-selections-and-cache.md) | Accepted |
| 0027 | 2027-01-01 | [Original timestamps in the event index](0027-event-index-timestamps.md) | Accepted |
| 0028 | 2027-01-02 | [Bidirectional vector-based chronological presentation index](0028-chronological-presentation-index.md) | Accepted |
| 0029 | 2027-01-02 | [Two-level event body caching and viewport-driven prefetch](0029-viewport-prefetch.md) | Accepted |
| 0030 | 2027-01-02 | [Cache-only navigation preview and visible pressure recovery](0030-viewport-preview.md) | Accepted |
| 0031 | 2027-01-02 | [Qt Widgets and a virtual event table](0031-qt-event-table.md) | Accepted |
| 0032 | 2027-01-02 | [Responsive two-thread viewer and immutable viewport snapshots](0032-viewer-snapshots.md) | Accepted |
| 0033 | 2027-01-02 | [Independent viewer processes and windows](0033-viewer-workspaces.md) | Accepted |
| 0034 | 2027-01-02 | [Persistent event table layouts](0034-event-table-layouts.md) | Accepted |
| 0035 | 2027-01-02 | [Server recommendations for query optimization after the MVP](0035-query-optimization.md) | Accepted |

[ADR 0027](0027-event-index-timestamps.md) revises the ID-only representation of ADRs 0020 and 0026 and separates retrieval from chronological presentation.
[ADR 0028](0028-chronological-presentation-index.md) defines the headless chronological index for those entries.
[ADR 0030](0030-viewport-preview.md) adds navigation preview and pressure recovery to [ADR 0029](0029-viewport-prefetch.md).

ADRs 0031 through 0034 define the [future desktop viewer](../viewer-architecture.md).
[ADR 0035](0035-query-optimization.md) applies after the MVP and leaves current reader and database contracts intact.

[ADR 0021](0021-sqlite-event-layout.md) replaces the separate ingestion index of ADR 0007 and the SQLite version of ADR 0019. [ADR 0022](0022-persistent-database-identity.md) extends the origins and cache identity of ADRs 0013 and 0020.

[ADR 0020](0020-identifier-only-query-results-and-on-demand-event-retrieval.md) replaces the outer event projection of ADR 0011 and the event delivery and accounting rules of ADR 0013.

[ADR 0015](0015-fixed-utc-offsets-for-weaveql-calendar-operations.md) replaces the regional timezone model and boundary rules of [ADR 0014](0014-calendar-types-and-timezone-aware-temporal-comparisons.md). Its logical types, component comparisons and UTC arithmetic remain in force.

[ADR 0013](0013-pull-based-weaveql-execution.md) replaces only physical attachment delivery in [ADR 0011](0011-weaveql-sql-generation.md).

[ADR 0010](0010-pre-release-persistent-format-compatibility-policy.md) replaces only the automatic migration provisions of [ADR 0007](0007-database-local-event-ingestion-sequence.md). Its ingestion sequence remains in force.

[ADR 0005](0005-standalone-daemon-diagnostic-delivery.md) replaces only the daemon fallback destination in [ADR 0004](0004-local-client-diagnostics.md). The client policy remains in force.

## When to write an ADR

Write one when a change establishes or revises a constraint that other
components, deployments or future changes must respect. Consider these areas.

- Component boundaries, public APIs and ABI compatibility.
- Binary formats, compatibility policy, storage and persistence models.
- Synchronization, ownership, resource lifetimes and recovery after failure.
- Integrity and durability guarantees, or significant performance trade-offs
  such as work permitted under the storage mutex.
- Query semantics and execution architecture, network protocols and
  distributed behavior.
- Major dependencies and platform abstractions.

Routine fixes, local refactors, small optimizations, ordinary implementation
choices and individual tests need no ADR unless they change such a decision.

## Creating a record

1. Check the index and relevant specifications. Copy the [template](template.md)
   to `docs/adr/NNNN-descriptive-decision-title.md` using a lowercase kebab-case
   title. Start at `0001` and use the next sequential four-digit ID. Check for
   concurrent additions before merging. Never reuse an ID, even after rejection.
2. Use the actual recording date in `YYYY-MM-DD` form. For a retrospective
   record, distinguish the recording date from any documented historical date.
   Cite evidence or explicit author direction. Leave unknown rationale, dates
   and alternatives unknown. An existing implementation alone cannot establish
   why a choice was made or that the author approved it.
3. Append a linked row in recording order and remove the empty-index notice
   on the first addition. Keep the ID, date, title and status in sync. Keep
   older rows in place when status changes.

## Lifecycle

| Status | Meaning |
| --- | --- |
| Proposed | Awaiting review. This is the default for new records. |
| Accepted | Explicitly approved by the project author. Applies within its stated scope. |
| Rejected | Considered and declined. Keep the record and any documented reason. |
| Deprecated | No longer applicable, with no direct replacement. |
| Superseded | Replaced by an accepted successor. Link to the successor. |

Record explicit author approval before marking a decision Accepted. A decision
already approved by the author may be recorded directly as Accepted. Preserve
the original decision and rationale after acceptance. Minor editorial fixes,
status updates and relationship links are permitted. Never silently change
the meaning of a historical record.

For a replacement, create a new ADR explaining the changed circumstances and
rationale. Link it to the predecessor as a proposed replacement. The existing
decision remains in force during review. On acceptance, mark the predecessor
Superseded, add reciprocal **Supersedes** and **Superseded by** links, and
update both index entries. A rejected replacement leaves its predecessor in force.

## Working with OpenSpec

- **Proposal.** Identify architectural impact and cite relevant ADRs, if any.
- **Design.** Review applicable decisions. In `design.md`, identify choices
  needing a new record and link to the proposed ADRs. Keep change-specific
  implementation details in the design and durable rationale in the ADR.
- **Implementation.** Follow accepted decisions. Flag conflicts explicitly
  and document any proposed replacement before departing from a decision.
- **Verification.** Compare the implementation, affected specifications and
  applicable ADRs. Check index entries and both directions of replacement
  links. Report proposed records awaiting author approval. Completing or
  archiving a change does not establish acceptance.

The [project configuration](../../openspec/config.yaml) carries these rules
across changes. Keep durable links pointed at the ADRs and capability specs,
since OpenSpec moves change directories on archival.
