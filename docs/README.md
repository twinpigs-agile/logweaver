# LogWeaver documentation

## Architecture and specifications

- [Architecture decision records](adr/README.md) list the decisions, their status and their relationships.
- [OpenSpec capabilities](../openspec/specs/) describe current behavioral requirements.
- [Shared local storage](../src/storage/README.md) covers configuration, deployment and recovery.

## WeaveQL

- [Query execution](weaveql-query-execution.md) covers local reads, caller-owned continuations and attachment ranges.
- [W3 verification](weaveql-execution-verification.md) records transaction checks, limits, measurements and test results.
- [SQL generation](weaveql-sql-generation.md) describes the C++ interface, parameters, result columns and SQLite semantics.
- [W2 through W2.2 verification](weaveql-sql-verification.md) covers operations, numeric precision, query plans and limitations.

## Future desktop viewer

- [Viewer design](viewer-design.md) describes event selection, delivery and ownership.
- [Viewer navigation](viewer-navigation.md) covers relative scrolling, contextual search, history, bookmarks and live updates.

## Engineering reviews

- [Reliability audit](reliability-audit.md)
- [Local circular buffer memory access](local-buffer-access-review.md)
- [OpenSpec baseline review](openspec-baseline-review.md)
