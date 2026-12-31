# Tasks

## 1. Event sequence and migration

- [x] 1.1 Replace the watermark API and allocate per inserted event. Verify retries, exhaustion, replacement, connection coordination, retention and rollback with synthetic fixtures.
- [x] 1.2 Create version 2 and migrate both layouts. Verify preserved fields, checkpoint history, formatting, constraints, failed upgrade and read-only reopen.
- [x] 1.3 Document deployment and SQL ranges. Verify indexed forward, backward, bounded and fixed selection with gaps and late arrivals.

## 2. Integration

- [x] 2.1 Run full Release, ASan and UBSan suites and check failures.
- [x] 2.2 Run strict OpenSpec validation and compare code, specs and ADRs. Check links, index, pending decisions and diff.

## Workflow follow-up

- Archive after verification and verify the merged specifications.
- Run bash prepare_texts.sh and verify all four bundles.
