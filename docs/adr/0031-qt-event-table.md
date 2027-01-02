# ADR 0031 — Qt Widgets and a virtual event table

- **Date** 2027-01-02
- **Status** Accepted

## Context

Millions of materialized events need standard desktop navigation and
accessible selection while only a small region has bodies. The architect
approved the native toolkit and table in V0.2.

## Decision

Build the future GPL-3.0-only viewer with C++20, CMake and Qt 6 Widgets.
Use QTableView with a virtual QAbstractTableModel, QStyledItemDelegate
and QHeaderView. Keep uniform row geometry and configurable horizontal
sections. Reuse the native RPC, index and viewport components. Keep Qt,
RPC and viewer dependencies outside the logging library.

## Alternatives considered

QTableWidget would encourage per-cell objects. A custom QAbstractScrollArea
would require rebuilding selection, accessibility and navigation. Revisit
it only for a measured material limitation that reasonable adaptations
of the chosen table cannot address.

## Consequences

No QML, Qt Quick, JavaScript or mandatory GPU acceleration is needed.
Verify the proposed Qt 6.9 minimum, section memory, signed coordinate
limits and distribution requirements during graphical integration.

## Related decisions and specifications

- [Index](0028-chronological-presentation-index.md) and [snapshots](0032-viewer-snapshots.md)
- [Desktop contract](../../openspec/specs/desktop-viewer/spec.md) and [architecture](../viewer-architecture.md)
