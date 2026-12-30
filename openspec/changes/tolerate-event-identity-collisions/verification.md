# Verification report for tolerate-event-identity-collisions

| Dimension | Result |
| --- | --- |
| Completeness | 5/5 tracked tasks complete. All six modified requirements and two additions have implementation evidence. |
| Correctness | Reviewed 25 scenarios against the collector, SQLite backend, daemon and regression tests. |
| Coherence | Consistent with the proposal, design, existing transaction and locking conventions and Accepted ADR 0001. |

## Evidence

Paths below are relative to the repository root.

| Requirement | Implementation | Regression coverage |
| --- | --- | --- |
| Commit before progress | `src/daemon/collector.cpp:203-226` | Collector tests for failed second store, lost acknowledgement, committed collisions and later writes |
| Restart reconciliation | `src/daemon/collector.cpp:60-124` | SQLite offline rollback with and without retention, expired checkpoint, evicted checkpoint and repeated open |
| Unresolved collisions | `src/daemon/collector.cpp:79-124,147-162` | Two starts with matching or absent live tip, contradictory durable checkpoints, stopped collector |
| Bounded collision reporting | `src/daemon/database.hpp:66-85`, `src/daemon/collector.cpp:104-144,212-220` | 500 SYSTEM conflicts, full ring fallback, failed commit and immediate report suppression |
| Atomic publication | `src/daemon/sqlitedatabase.cpp:438-512` | Independent readers, aborting checkpoint triggers and mixed snapshots |
| Retry and durable floor | `src/daemon/sqlitedatabase.cpp:419-512` | Sparse counters, overlapping retries, expiration, event-only and checkpoint-only floors |
| Authoritative collision outcomes | `src/daemon/sqlitedatabase.cpp:438-512` | 101–105 mixed input, cross-ring and expired tails, malformed values, missing identity and contradictory CRCs |
| Collection and outage scheduling | `src/daemon/application.cpp:95-190` | Daemon subprocess tests for restart, continued collection, fatal metadata contradiction and transient outages |

The successful insertion path uses the existing conflict clause. One checkpoint
query per snapshot checks relevant durable evidence, including the prior tip.
Database work and diagnostics have separate lock scopes. Persistence reports
follow successful commit. Storage layout, writer behavior and schema are unchanged.

## Checks

- Strict OpenSpec validation passed for the change and all 22 items.
- Windows Debug with Conan, CMake and Ninja passed 335 CTest cases.
- Ubuntu 24.04 Debug in WSL with Conan dependencies, CMake and Ninja passed 340 CTest cases.
- Checked the ADR index, relative links and project diff. No ADR awaits approval.

No critical issues or warnings found. The change remains open for review.
The offline copy tests simulate rollback. They cannot establish physical
power-loss durability or recover evidence already lost to retention.
