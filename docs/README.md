# LogWeaver documentation

## Architecture and specifications

- [Architecture decision records](adr/README.md) list the decisions, their status and their relationships.
- [OpenSpec capabilities](../openspec/specs/) cover current contracts and explicitly labeled future requirements.
- [Shared local storage](../src/storage/README.md) covers configuration, deployment and recovery.

- [Source UTC offsets](source-offsets.md) describes schedule ownership, failure behavior and v8/v5 storage.
- [SQLite v5 performance and verification](sqlite-performance.md) compares layouts, index costs and database identity.

## WeaveQL

- [Language reference](weaveql-language.md) includes grammar, types, operators and the C++ interface.
- [Worked examples](weaveql-examples.md) contains 38 executable programs.
- [W4 and W4.1 verification](weaveql-language-verification.md) records integration, regressions and measurements.

- [Calendar semantics](weaveql-temporal-semantics.md) covers date ranges, recurring times, UTC arithmetic and fixed UTC offsets.
- [W3.3 verification](weaveql-fixed-offset-verification.md) records conversion and continuation tests, SQLite plans and regression results.
- [W3.2 verification](weaveql-temporal-verification.md) documents the earlier named-zone implementation and its platform limits.
- [Query execution](weaveql-query-execution.md) covers index entries, ordered event loading and attachment ranges.
- [W4.2 verification](weaveql-identifier-verification.md) covers delivery, query plans and measurements.
- [W3 verification](weaveql-execution-verification.md) records transaction checks, limits, measurements and test results.
- [SQL generation](weaveql-sql-generation.md) describes the C++ interface, parameters, result columns and SQLite semantics.
- [W2 through W2.2 verification](weaveql-sql-verification.md) covers operations, numeric precision, query plans and limitations.

## Local query RPC

- [Protocol](rpc-protocol.md) describes the native interfaces, ownership and limits.
- [N2.2 verification](rpc-n22-verification.md) covers the timestamp index, RPC compatibility, delivery costs and retrieval order.
- [N2.1 verification](rpc-n21-verification.md) covers independent selections, viewport order, the shared cache and event-driven publication.
- [N2 verification](rpc-n2-verification.md) covers daemon integration, resource limits, Python and measurements.
- [N1 verification](rpc-prototype-verification.md) includes the optional build, tests, measurements and integration assessment.

## Desktop viewer

- [Desktop architecture](viewer-architecture.md) covers the future Qt table, process and thread ownership, snapshot delivery and planned graphical acceptance checks.
- [Workspace and interaction](viewer-interaction.md) covers independent windows, settings, gestures, inspection and the query editor.
- [Optimize this query](query-optimization.md) describes post-MVP server recommendations and administrative boundaries.

- [Navigation latency](viewer-navigation-latency.md) compares V0.1.1 policies across independent KJ turns.
- [Viewport caching and prefetch](viewer-prefetch.md) covers local rendering, asynchronous demand and V0.1 measurements.
- [Chronological index](viewer-index.md) documents V0, its integration boundary and measured costs.
- [Viewer design](viewer-design.md) describes event selection, delivery and ownership.
- [Viewer navigation](viewer-navigation.md) covers relative scrolling, contextual search, history, bookmarks and live updates.

## Engineering reviews

- [Reliability audit](reliability-audit.md)
- [Local circular buffer memory access](local-buffer-access-review.md)
- [OpenSpec baseline review](openspec-baseline-review.md)
