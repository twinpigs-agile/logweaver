# Version 1 compatibility verification

## Scope

This follow-up preserves the [batch decision](../../../../docs/adr/0006-database-local-ingestion-batch-identifiers.md) and the earlier change. Compared the working tree with the previous review bundles. Earlier test assertions remain present. Creation DDL, the upgrade transaction, the checks on singleton contents and the entire event insertion and retention paths remain unchanged.

- `src/daemon/sqlitedatabase.cpp` validates the strict main-schema rowid table with the shared column checks. It requires the INTEGER primary key with SQLite's implicit rowid behavior and a non-null INTEGER watermark. Neither has a declared default. Index verification for events and layout verification for both WITHOUT ROWID tables remain active.
- `src/daemon/sqlitedefinition.hpp`, registered in `CMakeLists.txt`, compares the two supported definitions as token streams. The main catalog supplies the type, name, associated table and SQL. The original creation literals define both checks and the entire BEFORE INSERT guard, including the abort message. Matching runs only at open and needs no writer slot on version 1.
- `tests/daemon/test_sqlitedatabase.cpp` adds seven tests with isolated SQLite fixtures. The [compatibility notes](../../../../README.md#version-1-compatibility) and [design](design.md) describe intentional limits. Only the SQLite persistence specification changed in this follow-up.

## Functional results

| Scenario | Result | Observation |
| --- | --- | --- |
| SC1 | Pass | OriginalVersionOneReopensWhileWriterHasUncommittedChanges read the prior committed snapshot while another connection held BEGIN IMMEDIATE. The original rows, checkpoint and batch remained intact. |
| SC2 | Pass | EquivalentStateAndGuardFormattingReopens accepted extra spacing around declarations, punctuation and constraints. |
| SC3 | Pass | Compact and multiline definitions, blank lines and indentation reopened successfully. |
| SC4 | Pass | Mixed-case DDL, types, keywords and trigger expressions were accepted. |
| SC5 | Pass | Block and line comments between tokens were accepted. Comment markers in quoted text remained data. |
| SC6 | Pass | StateConstraintsAreRequiredEvenForPlausibleRows rejected missing, different and relaxed singleton checks. StateLayoutMustMatchTheStrictRowidTable exercised incompatible metadata. |
| SC7 | Pass | Missing, reversed, weaker and commented-out nonnegative checks were rejected. |
| SC8 | Pass | GuardMustRejectUnnumberedEventInserts rejected unrelated behavior, another table, timing or operation, changed thresholds, IGNORE and changed literal text. Reformatted guards still rejected the old insert. |
| SC9 | Pass | ReformattedDefinitionsPreserveHistoryAndContinueNumbering preserved a historical row, two numbered batches, identities, CRCs, messages, attachment, checkpoint, version and watermark. Opening did not change data_version. The next row received batch 3. |
| SC10 | Pass | ExpectedDdlCanBeReformattedIndependently compared stored SQL against alternate expected literals and checked token boundaries, doubled apostrophes, comment handling and operator distinctions. |

The comparison recognizes the supported forms only. Alternative identifier quoting, different CHECK expressions and other equivalent rewrites are outside the contract. No schema migration, extension, new ADR or public API is needed.

## Regression and build results

- Windows x64 MinGW 15.2 Debug passed 379/379, including all 372 previous cases. Windows x86 MSVC client-only Release passed 276/276.
- WSL Linux x86-64 GCC 13.3 Debug, ASan and UBSan each passed 384/384 with matching case lists. Both sanitizer builds instrumented all 66 project object rules. No sanitizer diagnostics were reported. External libraries were outside this instrumentation.
- Both x64 platforms ran the same 51 SQLite and 30 collector tests, including ReopenRejectsInconsistentOrUnsupportedLayouts. Ordinary x64 Release builds compiled and ran the daemon version command without sanitizer flags or runtime dependencies.
- Strict OpenSpec validation passed for the active change and 21 specifications. No ADR awaits acceptance. Native macOS was not exercised.
