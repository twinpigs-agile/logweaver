# Phase 3C verification

2026-12-30. The code, nine capability deltas and Accepted ADRs 0001–0004 agree. The storage synchronization and event collection requirements already describe the retained ownership and collision contracts. No decision awaits acceptance.

## Executions

| Configuration | Result |
| --- | --- |
| Windows x64 MinGW 15.2 Debug, complete CTest | 353/353 with the daemon |
| Windows x86 MSVC 19.51 Release, CTest with daemon disabled | 276/276, executable identified as PE i386 |
| Linux x86-64 WSL GCC 13.3 Debug, AddressSanitizer | 232/232 |
| Linux x86-64 WSL GCC 13.3 Debug, UndefinedBehaviorSanitizer | 232/232 |
| Windows x64 MinGW shared Release, tests and daemon disabled | Built with -O3 and NDEBUG. No sanitizer flags or DLL imports. Both public C functions exported. |

Both Linux builds used separate Ninja directories, C and C++ debug flags `-g -fsanitize=<check> -fno-sanitize-recover=all -fno-omit-frame-pointer -fno-pie` and executable linker flags `-fsanitize=<check> -no-pie`, with check set to address or undefined. The daemon and examples were disabled. Build logweaver_tests, logweaver_crash_tests, logweaver_client_tests and logweaver_mutex_tests. Run CTest with `--timeout 120 -j 2 --no-tests=error --output-on-failure` and the following filter.

```text
^(Batch|Collection|Record|Ring|Snapshot|Logger|StorageTest|StorageConfigTest|StorageReportTest|TouchMemory)
```

Build rules confirmed instrumentation of implementation and fixture translation units. The final selected names matched across runtimes, including the prior 173 cases. No runtime error was reported on the final runs. The initial ASan allocation mismatch was in the test replacements. The nothrow overloads now use the same allocator. An initial narrower build exposed an unconditional 2 GiB expectation, now checked against the complete native window. No compiler checks were disabled.

## Observations

C1–C5, the public interrupted link and the numeric window boundaries passed on both Windows widths and in both Linux runs. C6 passed in the Windows x64 daemon tests. The detailed findings are in `docs/local-buffer-access-review.md` and `docs/reliability-audit.md`. Reviewed creation and reopening limits before mapping. No oversized physical file, mixed-width lock sharing, ARM64 or macOS execution was attempted.

Strict change and project validation passed. The index and local documentation links were checked. Historical review sections were preserved. No public API, binary layout, synchronization primitive or ordinary placement change was required.
