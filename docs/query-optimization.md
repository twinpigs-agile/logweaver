# Optimize this query

**Deferred until after the MVP.** [ADR 0035](adr/0035-query-optimization.md)
and the [future contract](../openspec/specs/query-optimization/spec.md)
describe an interaction and a capability boundary. There is no current
administration endpoint, plan analyzer, optional-index manager or graphical
action. [Local query RPC](rpc-protocol.md) remains a reader interface.

## From query to recommendation

A user opens or executes a WeaveQL query and chooses **Optimize this query**
in the editor or active view. Knowledge of physical indexes is optional.
The viewer communicates only with the LogWeaver server. It never connects
to the database or generates administration SQL.

```text
Editor or active view                  LogWeaver server       Selected backend
Optimize this query -----------------> inspect query -------> capabilities and evidence
review zero or more suggestions <----- weigh read and write costs
Details / Cancel                       no physical change
Apply with explicit approval --------> check privilege ------> asynchronous operation
status and outcome <------------------ report available progress
review optional changes -------------> approved removal where supported
```

Where available, use the original WeaveQL program, typed intermediate
representation, bound parameter characteristics, generated query,
mandatory and optional indexes, database statistics, execution plan and
backend capabilities. The [semantic analysis](../openspec/specs/weaveql-analysis/spec.md)
and [SQL generation](weaveql-sql-generation.md) provide a basis for
deterministic recommendations. AI assistance is a separate possibility
and is never required.

Consider single-column, composite, covering or partial indexes, updating
statistics, reusing an existing index or making no physical change.
Offer only supported options. For example, a frequent selective query
might benefit from an index that a broad scan seldom uses. Charge its
maintenance against every affected ingestion and consider overlapping
indexes before recommending it. An empty recommendation list is valid.

## Informed approval

Show observed query performance separately from estimated improvement.
Include expected disk growth, build cost, ongoing ingestion impact,
possible write interruption and overlapping indexes. Identify support for
online or concurrent construction and cancellation. Mark unreliable
estimates **unknown** and avoid fabricated precision.

- **Details** explains the rationale, proposed fields, relevant indexes,
  available database-specific plan and backend limitations.
- **Cancel** before approval leaves the database unchanged.
- **Apply** approves the specific recommendation. Only an authorized
  administrator can initiate the change. A read grant alone never suffices.

Keep the viewer interactive through asynchronous execution. Report status,
progress where supported and final success or failure. Offer cancellation
during execution only when supported. Allow later review and authorized
removal of optional optimizations where appropriate.

## Server responsibility

The conceptual administrative capability covers database information,
supported features, mandatory and optional index inventories, analysis,
approved application, status, supported cancellation and optional removal.
Names, signatures, authorization mechanism and job recovery remain open.
These are outside the current wire schema.

Protect mandatory LogWeaver structures from ordinary changes and removal.
Future validation must distinguish approved optional objects from required
ones without weakening required checks. The [current SQLite contract](../openspec/specs/sqlite-persistence/spec.md)
and [mandatory v5 layout](adr/0021-sqlite-event-layout.md) remain in force.
Optional structures must preserve WeaveQL semantics, event identity, original
content, ingestion numbering, historical pagination and incremental
acknowledgment. The server owns backend-specific execution and safety.

SQLite is first. [SQLite permits one writer at a time](https://www.sqlite.org/lang_transaction.html),
so building an index can contend with the persistence writer even while
readers progress. The future server must account for possible ingestion
interruption. PostgreSQL is planned after the MVP. Its [concurrent index
builds](https://www.postgresql.org/docs/current/sql-createindex.html#SQL-CREATEINDEX-CONCURRENTLY)
can allow writes but incur extra scans, waits and resource load. Determine
actual support per backend and operation. Never assume online construction,
usage statistics, progress, cancellation or uninterrupted writes.
