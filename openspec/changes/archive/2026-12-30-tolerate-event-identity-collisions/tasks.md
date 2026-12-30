# Tasks

## 1. Atomic collision handling

- [x] 1.1 Return bounded committed outcomes from Database, SQLite and the fake. Document the contract and cover mixed snapshots, retries, retention, cross-ring CRCs, rollback and malformed evidence with GoogleTest.

## 2. Collector and daemon

- [x] 2.1 Reconcile all live history and handle committed collisions with bounded non-evicting diagnostics. Cover two starts, offline rollback with and without retention, cursor progress, SYSTEM feedback and reporting failure in collector and SQLite tests.
- [x] 2.2 Verify continued daemon operation in a subprocess test and document power loss, collection, persistence and retention limits in README.

## 3. Integration verification

- [x] 3.1 Build and run the complete Debug CTest suites on Windows and WSL Linux, checking all results.
- [x] 3.2 Run strict OpenSpec validation and review the diff against proposal, design, deltas and ADR 0001. Check ADR links, index and pending approvals.
