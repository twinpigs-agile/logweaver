# Phase 3D verification

## Review of delivery paths

The [design](design.md) applies to the standalone daemon. The local client API, ABI, allocation-free ordinary writes, synchronization primitives, v6 format and database schema remain unchanged. The existing local-only client and storage-lifecycle requirements need no deltas.

| Production files | What changed |
| --- | --- |
| `src/storage/storage.hpp`, `storage.cpp` | An optional operation result replaces stored callbacks. Failed repair has a distinct origin so the daemon avoids a generic duplicate. The ordinary client takes its original no-argument lock without creating a report. |
| `src/daemon/output.hpp`, `host.hpp`, `CMakeLists.txt` | Add the daemon-only destination, severity, mode mapping and bounded formatting. |
| `src/daemon/diagnostics.hpp`, `application.cpp` | Create the pending recovery result before opening or acquiring storage. Keep the selected output alive through shutdown. Separate lifecycle fallback from direct operator errors. |
| `src/daemon/collector.hpp`, `collector.cpp`, `database.hpp` | Copy counter values before formatting, report collisions after commit and mark a consistency exception once its operator notice has been attempted. A failed reconciliation cannot replace that exception. |
| `src/daemon/host_posix.cpp`, `host_windows.cpp` | Use foreground stderr, detached local syslog or Unicode Windows Event Log. Preserve startup replies, instance control and service status. |

No external diagnostic operation remains reachable from a production scope while it owns the storage mutex. The storage layer can perform a local insertion and copy a result. It has no diagnostic callback. A guard constructed after the pending result releases before delivery, including during constructor unwinding. Open and verify have separate outer scopes. Subsequent messages use separate local values. Startup and control output in `main.cpp` and the hosts occurs outside storage ownership. External output can overlap an independent owner's work.

One acquisition permits one repair. Unavailable text is copied into 1,024 bytes including the terminator. An overlong bounded message retains at most 1,020 complete UTF-8 bytes followed by three dots. The fallback prefix counts in the final line. Failure fields remain numeric until delivery. A declined destination ends the attempt. Collector database calls have returned or unwound before delivery.

## Functional results

These cases use synthetic records, temporary storage, a test database and local capture destinations. The capture probe acquires the same mutex from a different thread. Limits on waits protect cleanup. No test depends on a system log entry or changes logging configuration.

| Case | Evidence and result |
| --- | --- |
| D1 | Passed. `LocalDiagnosticKeepsSurvivorsWithoutExternalCopy` retained the first record and inserted SYSTEM counter 2 without secondary output. |
| D2 | Passed. `FullSystemFallbackDoesNotEvictRetryOrChangeCounter` observed one post-release report, byte-identical storage and counter 6. |
| D3 | Passed. `RecoveryPrecedesEnclosingReportAfterRelease` retained the survivor, validated the repaired collection and wrote counter 2. |
| D4 | Passed. `FailedAccessDefersAndSuccessfulValidationResetsSuppression` checked missing identity, pending recovery, suppression and reset. The existing foreground capture also checks successful repair and repeated failure. |
| D5 | Passed. D2 and D3 also exercised refusal. No recursive delivery, new repair obligation, eviction or lost progress occurred. |
| D6 | Passed. `SlowDestinationAllowsAnotherOwnerToWrite` gated completion with promises. A second owner wrote counter 1 before the sender resumed. |
| D7 | Passed. `RollbackAndCollisionReportsFollowCommitAndRelease` observed silence after failure and ordered rollback and collision reports after commit. Consistency cases checked one notice, stopped progress and preservation of the original error even when reading the durable floor failed. Existing aggregation and retry cases passed. |
| D8 | Passed. `PendingOpenOutlivesBothConstructorExitPaths` covered successful repair and failed open. Process tests covered startup replies, failure exit status and graceful stop with unavailable SYSTEM. |
| D9 | Passed. `PendingTextOwnsUtf8PrefixAndExactFit` destroyed the source before delivery and checked a split character and exact fit. D3 checked two distinct messages in order. |
| D10 | Passed. `ExecutionModesSelectLocalDestinations` checked all four modes. This establishes selection only. |
| D11 | Passed. Phase 3C client and storage regressions include `TinySystemRingDropsReportSilentlyWithoutAnotherRepair`, optional detail allocation failure, interrupted write retry and loss of identity. |

The first D7 assertion expected just the reason. The original exception also included the ring, counter and both CRCs. The final test checks the entire original message.

## Builds and execution

- Windows x64 MinGW 15.2 Debug passed 363/363. Ordinary x64 Release built the daemon and shared client. The DLL exports both C entry points. Only the daemon imports the Event Log functions. Windows x86 MSVC Release passed 276/276 with the daemon disabled.
- Linux x86-64 under WSL, GCC 13.3 Debug passed 368/368 with the daemon enabled. The daemon references syslog and the client archive does not. SQLite 3.53.4 was built locally from cached sources.
- Separate Linux ASan and UBSan Debug builds each passed the same 368/368 tests with no runtime diagnostics. Checked all 66 object rules in each build, including daemon, collector and functional tests, for the selected sanitizer and disabled recovery. External SQLite and GoogleTest libraries were outside this instrumentation. Ordinary Windows and Linux builds had no sanitizer flags.
- A separate redirected foreground run on Windows Release and Linux Debug with an invalid temporary storage configuration returned 1, printed one error to stderr and left stdout empty.
- No native macOS, live Windows SCM, mixed-width sharing or system log retention and presentation checks were performed. Local policy can suppress entries. Windows formatted descriptions require a deployed source and message resource as described in the [operator guide](../../../../README.md#where-to-find-daemon-diagnostics).
