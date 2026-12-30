# LogWeaver OpenSpec baseline review

Reviewed revision `336106e` on main. This is an evidence and review record. The maintained requirements live in [openspec/specs](../openspec/specs). No uncommitted product source changes were present. The pre-existing untracked `.claude/` and `a.out`, generated files, external packages and build trees are outside the evidence set.

## A. Capability inventory

The baseline has 21 capabilities, 88 requirements and 239 scenarios. These are specification counts, independent of the number of executable tests. Each capability links to its complete baseline.

| Capability | Scope | Requirements | Scenarios |
| --- | --- | ---: | ---: |
| [configuration](../openspec/specs/configuration/spec.md) | Path priority, INI grammar, creation defaults and daemon options | 4 | 9 |
| [logging-client](../openspec/specs/logging-client/spec.md) | Client distribution, byte ABI, initialization, write path and prefork | 5 | 12 |
| [event-records](../openspec/specs/event-records/spec.md) | Event fields, framing, borrowed bytes and CRC | 5 | 11 |
| [ring-storage](../openspec/specs/ring-storage/spec.md) | Partition geometry, format, state copies and validation | 6 | 14 |
| [event-insertion](../openspec/specs/event-insertion/spec.md) | Routes, placement, eviction, counter reservation and publication | 4 | 10 |
| [ring-reading](../openspec/specs/ring-reading/spec.md) | Native iteration, structural checks, search and consumer positions | 4 | 13 |
| [record-batches](../openspec/specs/record-batches/spec.md) | Packed extraction, partial results and independent verification | 3 | 9 |
| [ring-snapshots](../openspec/specs/ring-snapshots/spec.md) | Physical copying, coverage proof, validation and publication | 5 | 14 |
| [storage-lifecycle](../openspec/specs/storage-lifecycle/spec.md) | Creation, discovery, cleanup, mapping and clock refresh | 3 | 10 |
| [storage-synchronization](../openspec/specs/storage-synchronization/spec.md) | Lock domains, ownership, abandonment and retry | 4 | 10 |
| [storage-recovery](../openspec/specs/storage-recovery/spec.md) | Replica authority, frame salvage, watermarks and diagnostics | 4 | 12 |
| [daemon-hosting](../openspec/specs/daemon-hosting/spec.md) | Control, readiness, lifecycle, outages and scheduling | 4 | 12 |
| [event-collection](../openspec/specs/event-collection/spec.md) | Synchronous collection, repair, reconciliation and commit progress | 5 | 13 |
| [sqlite-persistence](../openspec/specs/sqlite-persistence/spec.md) | One file, event representation, atomicity, retry and counter floor | 5 | 14 |
| [event-retention](../openspec/specs/event-retention/spec.md) | UTC cutoff, indexed cleanup, budget and scheduling | 3 | 8 |
| [weaveql-ir](../openspec/specs/weaveql-ir/spec.md) | Unresolved program, expression ownership and time context | 3 | 7 |
| [weaveql-types](../openspec/specs/weaveql-types/spec.md) | Schema, composite shapes, nullable levels and alignment | 4 | 11 |
| [weaveql-analysis](../openspec/specs/weaveql-analysis/spec.md) | Binding graph, built-ins, typed ownership and diagnostics | 3 | 9 |
| [weaveql-operations](../openspec/specs/weaveql-operations/spec.md) | Static signatures, comparisons, membership and reductions | 7 | 19 |
| [weaveql-queries](../openspec/specs/weaveql-queries/spec.md) | Source visibility, output, grouping and sorting | 5 | 17 |
| [source-preparation](../openspec/specs/source-preparation/spec.md) | Repository-only annotation and Git review bundles | 2 | 5 |

## B. Evidence and traceability

[README.md](../README.md) documents client, hosting, installation and persistence contracts. [src/storage/README.md](../src/storage/README.md) covers deployment, configuration, v6 distances, lifetime and copy boundaries. [CMakeLists.txt](../CMakeLists.txt) and [conanfile.txt](../conanfile.txt) separate the native client, daemon with SQLite, query module and GoogleTest targets. Fault-injection builds exercise interrupted writes without making those hooks a production interface.

History helped select the current contracts. Revision `32a531c` introduced v6 relative links and physical snapshots. Revision `0df0800` replaced the queue with synchronous collection. Revision `6e83dc1` consolidated SQLite persistence. Revisions `9996c69`, `550296a` and `336106e` distinguish IR construction, composite types and analysis. Earlier merged readers, queued collection and partitioned databases have no baseline requirements.

The following are principal evidence locations, with representative checks. Named tests demonstrate specific cases and do not certify every statement in their capability.

### configuration

- [src/platform/paths.cpp](../src/platform/paths.cpp), [src/ini.cpp](../src/ini.cpp), [src/storage/config.cpp](../src/storage/config.cpp), [src/daemon/daemonconfig.cpp](../src/daemon/daemonconfig.cpp), [examples/logweaver.conf](../examples/logweaver.conf), [examples/logweaverd.conf](../examples/logweaverd.conf) — `resolve_paths`, `StorageConfig::parse`, `DaemonConfig::load`
- [tests/storage/test_config.cpp](../tests/storage/test_config.cpp), [tests/storage/test_storage.cpp](../tests/storage/test_storage.cpp), [tests/daemon/test_daemon.cpp](../tests/daemon/test_daemon.cpp) — `StorageConfigTest.BinaryUnitsCommentsWhitespaceAndArbitraryOrder`, `StorageTest.HomeTakesPriorityOverPortable`, `DaemonTest.BadSettingsAreFatalBeforeReadiness`

### logging-client

- [include/logweaver/logger.h](../include/logweaver/logger.h), [include/logweaver/logger.hpp](../include/logweaver/logger.hpp), [src/logger.cpp](../src/logger.cpp), [src/platform/process.cpp](../src/platform/process.cpp), [src/ringbuffer/binary.hpp](../src/ringbuffer/binary.hpp), [CMakeLists.txt](../CMakeLists.txt) — `logweaver_write`, `client`, `touch_memory`, `register_pid_refresh`
- [tests/client/c_client.c](../tests/client/c_client.c), [tests/client/test_logger.cpp](../tests/client/test_logger.cpp), [tests/storage/test_storage.cpp](../tests/storage/test_storage.cpp) — `LoggerTest.InitializedWritesDoNotAllocate`, `LoggerTest.RepeatedAndNestedForksRetainStorageAndRefreshOnlyChildPid`, `StorageTest.LoggerTouchesAllCallerFieldsBeforeLocking`

### event-records

- [src/ringbuffer/record.hpp](../src/ringbuffer/record.hpp), [src/ringbuffer/record.cpp](../src/ringbuffer/record.cpp), [src/ringbuffer/binary.hpp](../src/ringbuffer/binary.hpp), [src/severity.hpp](../src/severity.hpp) — `RecordHeader::Layout`, `read_record`, `check_payload`
- [tests/ringbuffer/test_record.cpp](../tests/ringbuffer/test_record.cpp) — `RecordLayoutTest.FieldOffsets`, `RecordTest.EverySingleBitCorruption`, `RecordTest.Overlap`

### ring-storage

- [src/ringbuffer/storageformat.hpp](../src/ringbuffer/storageformat.hpp), [src/ringbuffer/ringbuffer.hpp](../src/ringbuffer/ringbuffer.hpp), [src/ringbuffer/ringbuffers.cpp](../src/ringbuffer/ringbuffers.cpp), [src/ringbuffer/ringbuffer.cpp](../src/ringbuffer/ringbuffer.cpp) — `RingState`, `valid_table`, `RingBuffers::validate`
- [tests/ringbuffer/test_ringbuffers.cpp](../tests/ringbuffer/test_ringbuffers.cpp), [tests/ringbuffer/test_ringbuffers_crash.cpp](../tests/ringbuffer/test_ringbuffers_crash.cpp) — `CollectionTest.CounterOrderingIsLocal`, `CollectionTest.GlobalWatermarkCannotLag`, `CollectionCrashTest.ReformatNeverAttachesOldRecordsToNewIdentity`

### event-insertion

- [src/ringbuffer/ringbuffers.cpp](../src/ringbuffer/ringbuffers.cpp), [src/ringbuffer/ringbuffer.cpp](../src/ringbuffer/ringbuffer.cpp) — `RingBuffers::reserve`, `RingBuffer::write_impl`
- [tests/ringbuffer/test_ringbuffer.cpp](../tests/ringbuffer/test_ringbuffer.cpp), [tests/ringbuffer/test_ringbuffers.cpp](../tests/ringbuffer/test_ringbuffers.cpp), [tests/ringbuffer/test_crash.cpp](../tests/ringbuffer/test_crash.cpp) — `RingBufferBoundaryTest.ExactFill`, `CollectionTest.InvalidClosingDistanceBlocksEvictionBeforeReservation`, `RingCrashBoundaryTest.CompleteEviction`

### ring-reading

- [src/ringbuffer/ringbuffers.hpp](../src/ringbuffer/ringbuffers.hpp), [src/ringbuffer/ringiterator.cpp](../src/ringbuffer/ringiterator.cpp), [src/ringbuffer/ringbuffer.cpp](../src/ringbuffer/ringbuffer.cpp) — `BasicIterator::seek`, `RingReader::resume`, `RingReader::unread_count`, `RingBuffer::find_after`
- [tests/ringbuffer/test_ringbuffers.cpp](../tests/ringbuffer/test_ringbuffers.cpp), [tests/ringbuffer/test_ringbuffer.cpp](../tests/ringbuffer/test_ringbuffer.cpp) — `CollectionTest.CorruptionStopsAtInteriorSubrangeBounds`, `CollectionTest.IndependentConsumersResumeAfterEviction`, `RingBufferTest.SingleRecord`

### record-batches

- [src/ringbuffer/ringiterator.cpp](../src/ringbuffer/ringiterator.cpp), [src/ringbuffer/recordbatch.hpp](../src/ringbuffer/recordbatch.hpp) — `RingReader::copy_by_counter`, `RingReader::copy_from`, `RecordBatch::validate`
- [tests/ringbuffer/test_recordbatch.cpp](../tests/ringbuffer/test_recordbatch.cpp), [tests/ringbuffer/test_ringbuffers_crash.cpp](../tests/ringbuffer/test_ringbuffers_crash.cpp) — `BatchTest.WholeRecordsOnlyAtEveryDestinationBoundary`, `CollectionCopyTest.OneStorePerPhysicalRun`

### ring-snapshots

- [src/ringbuffer/ringsnapshot.cpp](../src/ringbuffer/ringsnapshot.cpp), [src/ringbuffer/ringsnapshot.hpp](../src/ringbuffer/ringsnapshot.hpp) — `RingReader::snapshot_after`, `RingSnapshot::validate`
- [tests/ringbuffer/test_ringsnapshot.cpp](../tests/ringbuffer/test_ringsnapshot.cpp), [tests/ringbuffer/test_ringbuffers_crash.cpp](../tests/ringbuffer/test_ringbuffers_crash.cpp) — `SnapshotTest.HintInsidePayloadNeverBecomesATraversalRoot`, `SnapshotLifetimeTest.DestroyedStorageBeforeValidationAndIteration`, `CollectionCopyTest.SnapshotUsesOnlyPhysicalSpansAndDefersPayloadChecks`

### storage-lifecycle

- [src/storage/storage.cpp](../src/storage/storage.cpp), [src/platform/mappedfile_posix.cpp](../src/platform/mappedfile_posix.cpp), [src/platform/mappedfile_windows.cpp](../src/platform/mappedfile_windows.cpp), [src/platform/clock_posix.cpp](../src/platform/clock_posix.cpp), [src/platform/clock_windows.cpp](../src/platform/clock_windows.cpp) — `Storage::open_default`, `cleanup_staging`, `MappedFile::publish`, `sample_clock`
- [tests/storage/test_storage.cpp](../tests/storage/test_storage.cpp) — `StorageTest.InterruptedCreationNeverPublishesPartialFile`, `StorageTest.PartitionMismatchLeavesHealthyMutexClean`, `StorageTest.ChangedBootRefreshesOnlyClockMetadata`

### storage-synchronization

- [src/platform/namedmutex.hpp](../src/platform/namedmutex.hpp), [src/platform/namedmutex_linux.cpp](../src/platform/namedmutex_linux.cpp), [src/platform/namedmutex_windows.cpp](../src/platform/namedmutex_windows.cpp), [src/platform/namedmutex_macos.cpp](../src/platform/namedmutex_macos.cpp), [src/storage/storage.cpp](../src/storage/storage.cpp) — `NamedMutex::Guard`, `NamedMutex::acquire`, `Storage::Access`
- [tests/platform/test_namedmutex.cpp](../tests/platform/test_namedmutex.cpp), [tests/storage/test_storage.cpp](../tests/storage/test_storage.cpp) — `NamedMutexTest.OwnerThreadExitsWhileProcessLives`, `NamedMutexTest.DeathDuringRecoveryAndBeforeRelease`, `StorageTest.DifferentUserAndSymbolicAliasShareRecovery`

### storage-recovery

- [src/ringbuffer/ringbuffer.cpp](../src/ringbuffer/ringbuffer.cpp), [src/ringbuffer/ringbuffers.cpp](../src/ringbuffer/ringbuffers.cpp), [src/storage/storage.cpp](../src/storage/storage.cpp) — `RingBuffer::repair_impl`, `RingBuffers::repair`, `Storage::recover`, `Storage::report`
- [tests/ringbuffer/test_crash.cpp](../tests/ringbuffer/test_crash.cpp), [tests/ringbuffer/test_ringbuffers_crash.cpp](../tests/ringbuffer/test_ringbuffers_crash.cpp), [tests/ringbuffer/test_ringbuffers.cpp](../tests/ringbuffer/test_ringbuffers.cpp), [tests/storage/test_storage.cpp](../tests/storage/test_storage.cpp) — `RingCrashTest.OnlyPendingReservationSurvivesRepeatedRepair`, `CollectionCrashTest.TornRepairOfWholeFrontEdge`, `CollectionRecoveryTest.ExhaustedCrcBudgetPreservesGoodRecord`, `StorageTest.TinySystemRingUsesFallbackWithoutTriggeringAnotherRepair`

### daemon-hosting

- [src/daemon/main.cpp](../src/daemon/main.cpp), [src/daemon/host.hpp](../src/daemon/host.hpp), [src/daemon/host_posix.cpp](../src/daemon/host_posix.cpp), [src/daemon/host_windows.cpp](../src/daemon/host_windows.cpp), [src/daemon/application.cpp](../src/daemon/application.cpp) — `Host::ready`, `run_application`, `Application::collect`
- [tests/daemon/test_daemon.cpp](../tests/daemon/test_daemon.cpp), [tests/daemon/noisy_application.cpp](../tests/daemon/noisy_application.cpp) — `DaemonTest.BackgroundReadinessIsIndependentOfStandardStreams`, `DaemonTest.InitialDatabaseFailureRetriesWithoutFlooding`, `DaemonTest.StopInterruptsLongWaitWithoutStartingAnotherPass`

### event-collection

- [src/daemon/collector.cpp](../src/daemon/collector.cpp), [src/daemon/database.hpp](../src/daemon/database.hpp), [src/storage/storage.cpp](../src/storage/storage.cpp) — `Collector::restore`, `Collector::snapshot`, `Collector::collect_once`, `Collector::stop`
- [tests/daemon/test_collector.cpp](../tests/daemon/test_collector.cpp) — `CollectorTest.CapacityOrderEmptyPassAndOneReusableBuffer`, `CollectorTest.InvalidPayloadRepairsAndRetriesDuringSamePass`, `CollectorTest.RollbackCannotHideConflictingHistoryBelowAbsentCheckpoint`

### sqlite-persistence

- [src/daemon/database.cpp](../src/daemon/database.cpp), [src/daemon/sqlitedatabase.cpp](../src/daemon/sqlitedatabase.cpp) — `open_database`, `Event`, `SQLiteDatabase::store`, `SQLiteDatabase::maximum_counter`
- [tests/daemon/test_sqlitedatabase.cpp](../tests/daemon/test_sqlitedatabase.cpp) — `SQLiteTest.AllFieldsAndBinaryLengthsSurviveReopen`, `SQLiteTest.CheckpointFailureRollsBackSnapshotAndKeepsIndependentCounterFloors`, `SQLiteTest.RestoredStorageCannotReuseExpiredCounters`

### event-retention

- [src/daemon/sqliteretention.hpp](../src/daemon/sqliteretention.hpp), [src/daemon/sqlitedatabase.cpp](../src/daemon/sqlitedatabase.cpp), [src/daemon/application.cpp](../src/daemon/application.cpp) — `select_keys`, `SQLiteDatabase::maintain`, `Application::collect`
- [tests/daemon/test_sqlitedatabase.cpp](../tests/daemon/test_sqlitedatabase.cpp), [tests/daemon/test_daemon.cpp](../tests/daemon/test_daemon.cpp) — `SQLiteTest.CleanupUsesTimeIndexAndPrimaryKeyAndTakesNoWriterLockWhenIdle`, `SQLiteTest.RetentionUsesUtcMidnightAndRevisitsLateArrivals`, `DaemonTest.CleanupRunsAfterCollectionAndRechecksLateArrivals`

### weaveql-ir

- [src/query/ir.hpp](../src/query/ir.hpp), [src/query/context.hpp](../src/query/context.hpp) — `Expression`, `Program`, `QueryContext`
- [tests/query/test_ir.cpp](../tests/query/test_ir.cpp) — `WeaveQL.HalfOpenUtcPredicateAndExecutionContextAreIndependent`, `WeaveQL.VisitTraversesMultipleNestedSourcesAndArbitraryOperands`

### weaveql-types

- [src/query/types.hpp](../src/query/types.hpp), [src/query/semantic.cpp](../src/query/semantic.cpp), [src/query/operations.cpp](../src/query/operations.cpp) — `event_schema`, `ResultType`, `merge`, `SemanticAnalyzer::operation`
- [tests/query/test_types.cpp](../tests/query/test_types.cpp), [tests/query/test_semantic.cpp](../tests/query/test_semantic.cpp) — `WeaveQL.NullabilityIsIndependentAtEachLevel`, `WeaveQLSemantic.ProjectedCollectionsKeepTheirSourceAcrossBindings`

### weaveql-analysis

- [src/query/semantic.hpp](../src/query/semantic.hpp), [src/query/semantic.cpp](../src/query/semantic.cpp) — `AnalyzedProgram`, `SemanticAnalyzer::resolve`, `SemanticAnalyzer::expression`, `SemanticError`
- [tests/query/test_semantic.cpp](../tests/query/test_semantic.cpp) — `WeaveQLSemantic.BindingErrorsIncludeUnusedBindingsAndNestedCycles`, `WeaveQLSemantic.RejectsMissingAndCyclicRecursiveNodes`, `WeaveQLSemantic.ComputedProjectionSurvivesSourceMutationAndDestruction`

### weaveql-operations

- [src/query/operations.cpp](../src/query/operations.cpp), [src/query/ir.hpp](../src/query/ir.hpp) — `check_arity`, `scalar_operation`, `membership_type`, `aggregate`
- [tests/query/test_semantic.cpp](../tests/query/test_semantic.cpp) — `WeaveQLSemantic.InvalidArityTypesAndDiagnostics`, `WeaveQLSemantic.MembershipConsumesListsAndProjectedSubqueries`, `WeaveQLSemantic.ExplicitSequencesReduceToNullableValuesExceptCount`

### weaveql-queries

- [src/query/semantic.cpp](../src/query/semantic.cpp), [src/query/semantic.hpp](../src/query/semantic.hpp) — `SemanticAnalyzer::query`, `output_name`, `check_group`, `predicate`
- [tests/query/test_semantic.cpp](../tests/query/test_semantic.cpp) — `WeaveQLSemantic.RejectsUnknownDuplicateOrAmbiguousFields`, `WeaveQLSemantic.GroupKeysMatchResolvedExpressionsAndPermitDerivedValues`, `WeaveQLSemantic.RejectsIllegalGroupingAndAggregateContexts`

### source-preparation

- [scripts/prepare_sources.sh](../scripts/prepare_sources.sh), [scripts/add_source_paths.py](../scripts/add_source_paths.py), [scripts/pack_sources.py](../scripts/pack_sources.py) — `source_files`, `add_path`, `source_changes`, `main`
- No dedicated suite found. Evidence is the scripts and commit d2153dc.

## C. Significant inferences

These are supported by implementation structure. The evidence is weaker than for the explicit public lifetime rules or the crash and copy tests.

- **Ring storage and insertion.** The complexity claims follow the descriptor loop in `RingBuffers::validate`, single counted walk in `RingBuffer::validate` and placement and invalidation walks in `RingBuffer::write_impl`. Count link work separately from byte copying and checksumming. The repair budget and exhaustive retry are exceptional costs. These bounds do not promise a wall-clock latency.
- **Ring reading.** A missing cursor position cannot distinguish per-ring eviction, repair, another ring's reservation or an interrupted write. `RingReader::resume` checks current geometry, counter and successor when needed. `unread_count` counts survivors. There is no exact lost-event count or notification.
- **Storage lifecycle.** The cleanup tests and `staging_id` establish the reserved naming convention. Exact directory iteration order, native handle values and allocation patterns on the recovery path are incidental. The ordinary no-allocation guarantee does not extend to opening, repair details or diagnostics.
- **WeaveQL queries.** `output_name` supplies one-based column_N names. `SemanticAnalyzer::query` resolves standalone ordering aliases separately from input expressions. These are current IR name-resolution rules, without a corresponding textual quoting or case-folding convention.
- **WeaveQL types and operations.** The distinction between shared and separately built subqueries follows the analysis cache and source propagation. `merge` checks exact ordered record field references. `comparable` accepts every scalar and recursively comparable tuples. This establishes static admission only. The numeric signatures including integer division producing real describe the analyzer's output, not evaluated numbers.
- **Source preparation.** File selection, replacement and bundle naming come from the tracked scripts. They were inspected without running the annotation step, which could rewrite product sources.

## D. Open questions for the author

| Capability | Observation and evidence | Decision still needed |
| --- | --- | --- |
| Event collection and storage recovery | `Collector::restore` reconciles the persisted floor on connection. Writers use only the mapped counter. `SQLiteTest.RestoredStorageCannotReuseExpiredCounters` constructs the collector before writing again. | Must restoring an old file require an offline reconciliation window before any writer starts? There is no database-aware barrier for independent clients. |
| Event retention | `SQLiteTest.MissingCommittedRowsAreAcceptedWithoutExpirationMetadata` accepts a missing committed row even with retention disabled. `SQLiteDatabase::store` compares surviving CRCs and the exact checkpoint. | Is the inability to distinguish authorized deletion from accidental loss acceptable for operational audits? The current retry contract deliberately accepts both. |
| Storage recovery | `RingBuffer::repair_impl` skips over accepted frames but searches byte by byte after a failed candidate. `RingBufferTest.ValidRecordInsideBlob` covers an intact outer record only. | If a damaged frame contains independently valid v6 bytes, should those bytes count as a survivor? A CRC alone cannot establish their original role. |
| Ring reading | `ReadCursor` carries neither UUID nor ring number. The storage guide assigns scoping and reset to consumers. | Is survivor-only progress sufficient or should consumers be able to distinguish lost history from benign counter gaps? No loss classification is specified. |
| Logging client | `invoke` maps ConfigError to configuration_error and system_error to platform_error. `open_config` can report an inaccessible config file as a filesystem error. | Is accessibility intended to be a platform error while invalid content is a configuration error? Tests clearly cover syntax and retry, less clearly permission failures. |
| WeaveQL queries and types | Field lookup resolves predefined and named references by spelling. Record merging in `operations.cpp` compares their variant identities. `output_name` can also generate a name chosen explicitly by a user. | Should structurally identical names from different reference kinds unify? Should generated names stay externally addressable? No parser rules settle this. |
| WeaveQL operations | `aggregate` treats any explicit sequence, including a list-valued column, as a reduction input. `COUNT` accepts zero or one operand. `FIRST`, `LAST` and `SINGLE` infer nullable elements. | Decide separately what counts as a row, which order is used and what SINGLE does with multiple elements. Current code provides no execution semantics. |
| WeaveQL analysis | `QueryContext` carries a half-open scope and NOW independently. `SemanticAnalyzer::analyze` accepts only a program. | Empty or inverted time scopes, applying the mandatory bounds and sampling NOW cannot be established from static analysis. |

## E. Contradictions and potential defects

### Confirmed differences in scope or wording

- **Initial outage timing.** The README says the first pass runs immediately. In `Application::start` and `run_application` an initial DatabaseError sets unavailable and delays the first retry by the interval. Immediate collection applies after an initially successful connection. The baseline makes the condition explicit.
- **Recovery diagnostic delivery.** The README describes a SYSTEM record after repair and mentions eviction as a fallback case. `Storage::report` also falls back on metadata, process-information and insertion failures. `StorageTest.TinySystemRingUsesFallbackWithoutTriggeringAnotherRepair` exercises a message that cannot fit. A successful repair cannot guarantee a persisted diagnostic.
- **Different validation domains.** `CollectionTest.CounterOrderingIsLocal` intentionally accepts equal counters across rings. SQLite keys exclude the ring and compare original CRCs. Therefore a storage validation success alone cannot guarantee successful collection. This is a tested difference in responsibilities, not evidence that either layer violates its contract.
- **Different numeric domains.** The v6 counter is unsigned 64-bit. SQLite rejects keys above INT64_MAX and WeaveQL uses signed integer literals. A representable ring identity can be unpersistable. Numeric replacement events do not solve identity overflow.

### Potential defects from static inspection

These are possible failure paths, not reproduced failures. Priority reflects potential impact.

1. **High — reuse before reconciliation.** A stale copy may admit writes below the durable floor before collector construction, including a repair report in `Storage::recover` or lifecycle diagnostics after a failed initial connection. `Application::start` normally connects before its startup report but the error branch cannot consult SQLite. If an old identity below the checkpoint has expired, no per-event CRC remains for comparison. A distinct new event may appear already collected. Normal restart tests do not prove safety in this ordering.
2. **High — repeatability of a rollback collision.** `Collector::restore` raises the counter before finishing its scan. On rollback it checks older history beyond a live matching checkpoint. On the next launch the raised floor can make rollback false, so the scan stops at that checkpoint. A conflict strictly below it might no longer be reported. `RollbackCannotHideConflictingHistoryBelowAbsentCheckpoint` covers a missing live checkpoint, a different branch. Whether the stop must survive restart needs confirmation.
3. **Medium — embedded frame salvage.** If an outer payload fails CRC, the physical scan may encounter a complete nested frame, potentially with a much higher counter. An intact outer payload suppresses nested candidates. Assess the damaged-outer case before promising protection from false survivors.
4. **Medium — malformed query depth.** Active expression and pending query checks stop graph cycles, but deeply nested acyclic inputs still recurse through analysis and type comparisons. No resource ceiling was found. There is no external query-input path in this revision.

No failing product test was observed. No fixes were made.

## F. Prioritized test gaps

| Priority | Capability | Missing or partial coverage |
| --- | --- | --- |
| High | Collection and persistence | Restore an old mapping after expiration, write on the same ring before reconnection, and repeat with database outage and a recovery diagnostic. Track identity, checkpoint and disposition across restart. |
| High | Collection | Exercise the older CRC conflict with an intact matching checkpoint and two consecutive restarts after the counter is raised. Assert whether a second launch remains blocked. |
| High | Recovery | Combine a corrupted outer record, embedded valid record, lost state and interrupted physical repair. Verify that ambiguous candidates do not silently become trusted history once policy is decided. |
| High | Synchronization and daemon hosting | Exercise macOS pthread abandonment and contention on actual Darwin, Windows SCM stop and shutdown under a service identity, and compatible Linux containers sharing a volume. Process tests on a single development host cannot demonstrate all deployment conditions. |
| Medium | Ring reading and snapshots | Extend seeded mutation coverage to stale hints inside valid-looking payloads and faults across a wrap during the second post-repair acquisition. Check bounded retries, empty failure publication and unchanged cursor. |
| Medium | WeaveQL | Cross-test empty list versus literal NULL for each reduction, record-name equivalence, generated alias collisions, invalid ordering directions, nullable predicates and structurally deep acyclic inputs. |
| Medium | Client and configuration | Exercise permission-denied configuration and mapping opens across OSes, verify exact public status codes and subsequent retry. |
| Low | Source preparation | In a disposable Git fixture cover staged plus unstaged edits, deletion and recreation under the same name, rename, BOM, CRLF and symlink exclusions. |

## Review and verification

A second pass compared the generated requirements and outcomes with the storage and query implementations, counterexamples in tests, platform hosts and deployment documentation. It narrowed tail checks to acquisitions needing data, clarified absolute cursor coordinates and reciprocal checks, distinguished group aggregates from explicit reductions, and separated the client-only build contract from daemon dependencies. Separate checks matched capability names and requirement counts to CLI discovery, checked scenario structure and local links, and verified the evidence paths and named tests.

OpenSpec 2.5.0 uses the project-scoped Codex skills in `.agents/skills/` and the spec-driven schema in [openspec/config.yaml](../openspec/config.yaml). The baseline is direct, with no change proposals or archive history. See the official [spec format](https://github.com/Fission-AI/OpenSpec/blob/main/docs/concepts.md), [Codex integration](https://github.com/Fission-AI/OpenSpec/blob/main/docs/supported-tools.md) and [project configuration](https://github.com/Fission-AI/OpenSpec/blob/main/docs/customization.md).

- `openspec list --specs --json` discovers all 21 capabilities. `openspec validate --specs --strict --no-interactive` passes all 21.
- Windows Debug used the Conan CMake preset, Ninja and CTest. All 324 tests passed.
- Linux Debug used Ubuntu 24.04 under WSL, Ninja, existing Conan SQLite package configuration and CTest. All 329 tests passed.
- No native macOS run was available. CTest counts are per configuration with overlapping suites. Neither execution validates unimplemented query evaluation, database migration, cross-host coordination or arbitrary power-loss durability.

The README roadmap for an interactive viewer, distributed logging, additional database drivers and time synchronization is outside this baseline. WeaveQL has no parser, optimizer, SQL compiler or execution engine here. Runtime NULL propagation, ordering of binary data, division by zero, string collation and overflow handling remain unspecified.
