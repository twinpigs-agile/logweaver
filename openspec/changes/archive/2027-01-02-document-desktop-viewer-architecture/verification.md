# V0.2 documentation review

## Boundaries checked

- [Selection and delivery](../../../../docs/viewer-design.md) retain the ID/time
  representation from ADR 0027, complete event batches from ADR 0020 and
  history continuity from ADR 0022. ADRs 0023 through 0026 remain in force
  within their stated scope. Provisional RPC blocks stay separate from the
  committed chronological rows of ADR 0028.
- Compared [navigation](../../../../docs/viewer-navigation.md) with
  [index resolution](../../../../src/viewer/chronologicalindex.cpp),
  [motion and admission](../../../../src/viewer/viewport.cpp),
  [tab scheduling](../../../../src/rpc/viewer.cpp) and
  [shared retrieval](../../../../src/rpc/prefetch.cpp). The 500 ms automatic
  interval, 100 ms rapid delay, held preview, settlement, visible pressure
  recovery and symmetric default are unchanged. The V0.1.1 report reflects
  the status of ADR 0030 at that time. The architect accepted it in V0.2.
- The [desktop contract](../../../../openspec/specs/desktop-viewer/spec.md)
  covers future graphical behavior, including simultaneous processes,
  independent windows, stale deliveries, overlapping workspace saves and
  the two-second stall. The [acceptance matrix](../../../../docs/viewer-architecture.md#future-graphical-acceptance)
  defines future measurements. No Qt implementation or graphical tests ran.
- Reviewed [clipboard time navigation](../../../../docs/viewer-navigation.md#clipboard-time-navigation)
  against positive ingestion IDs and the chronological lower bound.
  Checked the example UTC shift, fractional padding, negative epoch split,
  nearest ties and unsigned distances including both signed limits using
  integer arithmetic. These are documentation checks only.
- The [optimization contract](../../../../openspec/specs/query-optimization/spec.md)
  is deferred beyond the MVP. ADR 0021 and the current reader remain unchanged.
  Compared the five documented Cap'n Proto interfaces and index block types
  with the current schema. No administrative operations were added.

## Documentation checks

- Strict OpenSpec validation passed for the change and the main specs.
  The two new specifications match the deltas with 16 requirements and
  32 future scenarios. Archival closes only the documentation tasks.
- Checked local Markdown targets and fragments, all 35 ADR entries,
  dates, titles, statuses and reciprocal supersession links. No ADR
  awaits acceptance. Historical reports and earlier archives are intact.
- Reviewed tracked and untracked paths against the starting tree. Only
  README, documentation and OpenSpec files changed. No source, public API,
  build, dependency, database, protocol or test edits warranted a C++ run.
