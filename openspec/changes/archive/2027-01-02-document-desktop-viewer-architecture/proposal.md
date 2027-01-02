# V0.2 desktop viewer architecture

## Why

The headless viewer can merge millions of keys and load a bounded neighborhood.
Before graphical work starts, the desktop needs an explicit contract for
responsive interaction across windows while those operations are busy.

## What Changes

- Record author approval of ADR 0030 and the graphical direction built on ADRs 0020 through 0029.
- Define Qt table access, thread ownership, independent processes and windows, persistent layouts and future acceptance checks.
- Specify one-time transfer of exact occurrence times and nearest materialized navigation between independent views.
- Separate post-MVP server recommendations from event reading and mandatory SQLite structures.

## Capabilities

### New Capabilities

- `desktop-viewer` describes future graphical behavior over the existing headless components.
- `query-optimization` describes future, explicitly approved administration after the MVP.

### Modified Capabilities

None. The headless presentation, query RPC, WeaveQL and persistence contracts remain intact.

## Impact

Documentation and specifications only. No runtime, tests, dependency,
API, protocol or schema changes. Existing measurements remain historical.
