# Storage synchronization Specification

## Purpose

Coordinate local users of one mapped file on a single kernel. Participants must share a trusted stable directory, coherent mappings, access rights and the same native lock domain.

## Requirements

### Requirement: Shared lock domain

The storage mutex SHALL coordinate all handles using the same canonical storage and .lw-lock companion. Distinct storages are independent. Live files must not be replaced, truncated or resized. Hard-linked data files are rejected. Standalone named mutexes distinguish case and require 1 to 80 name bytes. Concurrent and interrupted first opens must preserve mutual exclusion.

#### Scenario: Container volume

- **WHEN** two compatible Linux processes use different mount paths to the same directory and companion
- **THEN** both serialize access to the same storage

#### Scenario: Invalid name

- **WHEN** a standalone mutex name is empty or 81 bytes long
- **THEN** construction fails

#### Scenario: Creator death

- **WHEN** the first opener dies during initialization
- **THEN** a later opener can acquire a usable mutex without replacing an active lock

### Requirement: Ownership and recovery obligation

Acquisition SHALL distinguish normal and abandoned exclusive ownership from failure without ownership. A nonrecursive guard remains on the acquiring thread and releases on destruction. Explicit recovery requests and abandoned acquisition require successful completion. Completion SHALL preserve ownership and the original acquisition status. Failure, exception or owner death before clean release passes recovery to the next owner, including after the last handle closes.

#### Scenario: Failed repair

- **WHEN** an abandoned owner releases without completing recovery
- **THEN** the next owner acquires exclusively with abandoned status

#### Scenario: Death after completion

- **WHEN** a repairer calls completion but dies before release
- **THEN** the next owner must still check the protected state

#### Scenario: Successful recovery

- **WHEN** a repairer completes recovery and releases normally
- **THEN** the next acquisition is normal

### Requirement: Native abandonment guarantees

Windows SHALL coordinate sessions sharing the Global kernel namespace and file identity, retaining a recovery marker across handle closure. Linux SHALL support robust process-shared owner death with compatible pthread layouts, shared futexes and open-file-description locks. macOS SHALL release on process death or pthread exit with pending recovery preserved. Forced Mach thread termination bypassing pthread cleanup is outside that guarantee.

#### Scenario: Owner thread exits

- **WHEN** a thread terminates through the supported native exit path while owning the lock and its process remains alive
- **THEN** another thread can acquire for recovery

#### Scenario: Repeated owner loss

- **WHEN** successive processes die holding the same lock
- **THEN** another participant can still obtain exclusive recovery access

### Requirement: Scoped live access

Storage SHALL complete required validation and repair before exposing abandoned access. Normal locked access requires no application heap allocation. Storage must outlive its guard. Callers must keep live readers, iterators and mapped records inside the protected scope, avoid recursive acquisition and use independent copies for work beyond release.

#### Scenario: Unlock before processing

- **WHEN** a reader takes a physical snapshot and releases the guard
- **THEN** another process can write while the first validates its own bytes

#### Scenario: Repair throws

- **WHEN** the protected storage cannot be recovered
- **THEN** no usable access escapes and recovery remains pending

### Requirement: External diagnostics after release

Storage ownership SHALL end before any external diagnostic output or callback on every exit, including constructor failure. Only local insertion and independent capture of report data are permitted during ownership. No delivery failure SHALL affect release or transfer of the recovery obligation.

#### Scenario: Blocked destination

- **WHEN** a secondary report is waiting for the destination
- **THEN** an independent participant can acquire the same storage and write

#### Scenario: Failed access construction

- **WHEN** required repair throws while acquiring access
- **THEN** the guard releases with recovery pending before the failure report is delivered
