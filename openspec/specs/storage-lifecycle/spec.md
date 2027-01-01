# Storage lifecycle Specification

## Purpose

Own a shared local file, its coordination object and v8 collection. Creation and opening use [storage synchronization](../storage-synchronization/spec.md).

## Requirements

### Requirement: Create or attach

Default open SHALL use events.lw and consult [storage settings](../configuration/spec.md) only for creation. Existing-only opens must fail on absence. Explicit paths bypass INI loading. Creation with explicit sizes and no mapping routes every level to ring zero. On reopen omitted settings are discovered and supplied settings must match. Every open validates and attempts [recovery](../storage-recovery/spec.md) as needed. A damaged existing file must never silently become a new storage.

#### Scenario: Configuration changed

- **WHEN** a healthy file exists and logweaver.conf has since become invalid
- **THEN** default open retains its original identity, sizes and routes

#### Scenario: Wrong partition

- **WHEN** an explicit size or mapping disagrees with a healthy file
- **THEN** opening fails without leaving a new recovery obligation

#### Scenario: Existing-only request

- **WHEN** the data file is absent
- **THEN** no data file is created

#### Scenario: Empty existing file

- **WHEN** a zero-length file already occupies the requested name
- **THEN** opening fails without reformatting it

### Requirement: Isolated publication and cleanup

Under the storage mutex a creator SHALL exclusively stage a new UUID and partition, initialize, validate and flush it before publication without replacement. Openers SHALL attempt scoped cleanup of interrupted `<filename>.lw-init-<high>-<low>` files with canonical decimal UUIDv4 halves. Cleanup skips links, directories, separate lock companions and mismatched published identities. Removal failure permits a later retry.

#### Scenario: Competing creators

- **WHEN** two processes concurrently create one missing path
- **THEN** they observe one published partition and storage UUID

#### Scenario: Interrupted publication

- **WHEN** the creator dies before renaming a fully initialized staging file
- **THEN** a later opener can remove that orphan and publish a complete file

#### Scenario: Unrelated candidate

- **WHEN** a similarly named file has its own .lw-lock companion
- **THEN** cleanup leaves it intact

### Requirement: Boot and clock metadata

Creation SHALL persist a storage UUID and platform clock sample including boot ID, time base, ticks per second, signed correction and monotonic anchor. Opening on the same boot preserves corrections. On a changed boot, opening SHALL publish a fresh clock generation with a reset correction without rewriting existing event timestamps, identity or counter. The low-level collection stores supplied clock values without sampling or correcting event times.

#### Scenario: Same boot

- **WHEN** a nonzero correction was saved and another process reopens
- **THEN** the saved clock metadata is retained

#### Scenario: Boot changed

- **WHEN** the stored boot ID differs from the platform sample
- **THEN** new writes can use the refreshed base while old record bytes are unchanged

#### Scenario: Invalid clock

- **WHEN** a clock update supplies a zero timer frequency
- **THEN** the invalid update is rejected

### Requirement: Local file extent

Creation and opening SHALL enforce the complete storage window limit before file creation or mapping and before narrowing the length. Only version 8 is supported during pre-release development. Opening a recognized unsupported version SHALL return unsupported_version without repair, reformatting, deletion or conversion. V8 offsets and counters SHALL retain their serialized widths across applications. Sharing requires compatible synchronization and a representable window for each participant.

#### Scenario: Existing file too large for this application

- **WHEN** the file length exceeds the local difference or file representation limit
- **THEN** opening fails without modifying the file, mapping its contents or attempting repair

#### Scenario: Previous encoding

- **WHEN** a version 7 file is opened with version 8 storage
- **THEN** opening fails with unsupported_version without changing any original bytes

### Requirement: Initial system timezone

Storage creation and opening SHALL prepare initial intervals outside the lock. Under ownership recheck existing coverage and keep an already current schedule. Failure to acquire offsets SHALL be nonfatal.

#### Scenario: Concurrent opening

- **WHEN** another process publishes current information before the opener acquires storage
- **THEN** the opener keeps the published intervals
