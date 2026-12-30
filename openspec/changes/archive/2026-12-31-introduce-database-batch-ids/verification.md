# Database ingestion batch verification

## Implementation review

- `src/daemon/database.hpp` defines the internal signed `batch_id_t` and database-wide `last_batch_id()`. The collector still uses only per-UUID floors and per-ring checkpoints to determine progress.
- `src/daemon/sqlitedatabase.hpp` and `src/daemon/sqlitedatabase.cpp` implement the persistent watermark, initialization, upgrade, schema checks and allocation. A nonempty store adds one prepared singleton SELECT inside BEGIN IMMEDIATE. Successful insertion of any number of rows adds one prepared UPDATE. Empty input adds neither. Each attempted insert binds one additional integer and evaluates a positive-value guard. The guard reads no table. Each new row also updates one non-unique index.
- An insertion that actually changes the table marks the transaction for publication. Existing rows, matches, expired evidence and discarded collisions keep their prior treatment. Exhaustion uses the existing identity lookup to resolve potential duplicates before rejecting any required new insertion. No payload is copied by the new C++ logic.
- Opening version 1 checks table structure, both indexes, the versioned state and guard definitions, the singleton and indexed bounds on surviving rows. This validation never derives a new identifier. User modifications of these definitions are unsupported. A missing watermark after deletion cannot be recovered from event history.
- The [design](design.md) and [ADR 0006](../../../../docs/adr/0006-database-local-ingestion-batch-identifiers.md) cover the compatibility decision. The [operator guide](../../../../README.md#database-local-ingestion-order) describes migration and range selection. The client, record format, WeaveQL, storage mutex, retention SQL, collector scheduling and Phase 3D diagnostic routing were left intact.

## Functional evidence

The tests use local synthetic records, owned temporary files and independent SQLite connections. Test names below refer to `tests/daemon/test_sqlitedatabase.cpp` unless otherwise indicated. The collector double in `tests/daemon/test_collector.cpp` also checks the committed watermark across an uncertain commit.

| Case | Result | Evidence |
| --- | --- | --- |
| BID1 | Pass | EmptyDatabaseUsesWal checks version, singleton, zero watermark and batch index. |
| BID2 | Pass | BatchesAdvanceOnlyForNewRowsAcrossRetriesAndReopen checks three rows at 1 and the original tail CRC and checkpoint. |
| BID3 | Pass | Separate inserts reach 1, 2 and 3. Real collector restart also checks the order in which two rings commit. |
| BID4 | Pass | IndependentConnectionsPublishInterleavedSourcesInCommitOrder checks decreasing UTC, interleaved UUIDs, separate ring indices and source floors. |
| BID5 | Pass | Empty input leaves both an empty database and an existing batch unchanged. |
| BID6 | Pass | A repeated snapshot and a cross-ring checkpoint-only update preserve 1. UncertainCommitRetriesIdempotently checks an acknowledged retry with one additional event. |
| BID7 | Pass | Original rows and an overlapping suffix have assignments 1,1,1,2,2. Mixed collisions and insertions have assignments 3,1,3,2,3 in counter order. |
| BID8 | Pass | AllConflictsAndExpiredCrossRingTailsUseOneAuthoritativeCrc checks three discarded collisions, original assignments and checkpoint progress. |
| BID9 | Pass | A failed checkpoint rolls back the prior watermark update. A separate declined state update rolls back the new events. Subsequent retries obtain the next number. |
| BID10 | Pass | Reopen reads 2 before assigning 3. A WAL reader retains its prior view through publication. |
| BID11 | Pass | ExpiredBatchesNeverReleaseTheirIdentifiers removes all rows, preserves 2 across restart, then assigns 3. |
| BID12 | Pass | Partial expiration retains just counter 5 in batch 3. |
| BID13 | Pass | A previous layout preserves fields including embedded zeros, blob, CRC, checkpoint and UTC index. The old insert fails. A forced last-DDL error rolls back the upgrade. Reopening rejects unexpected versions, missing state, changed columns, invalid index and replaced guard. |
| BID14 | Pass | The final signed identifier supports two rows. Duplication, cross-ring checkpoint advancement and collision handling still work. A fresh insertion fails atomically. |
| BID15 | Pass | SameOriginalRecordsCanBelongToDifferentBatches checks opposite insertion sequences and matching identities and CRCs. |
| BID16 | Pass | Two open connections alternate commits and observe one sequence. ReadersSeeEventsAndCheckpointsTogetherAndDoNotBlockWrites also exercises a busy writer and successful retry. |
| BID17 | Pass | The interval (1,3] returns counters 6,7,3 including late events. The plan references events_batch_id. A separate interval check follows expiration. |
| BID18 | Pass | OriginalCrcFollowsReplacementAndCheckpointAcrossRestart checks two replacement rows and one ordinary row sharing batch 1 with original CRCs. |

## Verification scope


- Windows x64 MinGW 15.2 Debug passed 372/372. Windows x86 MSVC Release passed 276/276 in the client-only configuration.
- Linux x86-64 WSL GCC 13.3 Debug, separate ASan and separate UBSan each passed the same 377/377 cases. No sanitizer diagnostics were found. Verified instrumentation on all 66 project object rules in each instrumented configuration. External SQLite and GoogleTest libraries were outside that instrumentation.
- The full Windows and Linux daemon-enabled runs included the same 44 SQLite and 30 collector tests. They used local SQLite 3.53.4. Release builds for both x64 hosts compiled the daemon and client without sanitizer flags. Both Release daemons printed their version.
- Strict OpenSpec validation passed for the active change and all 21 specifications. No ADR awaits acceptance.
- Scope limits include deterministic alternating connections and a separate writer contention case, a DDL failure inside the upgrade transaction in place of actual power loss, and no native macOS execution. The tests establish database behavior on the tested builds. They do not measure throughput or the disk space required to upgrade large databases.
