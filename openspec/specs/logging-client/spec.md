# Logging client Specification

## Purpose

Expose local recording through the C ABI and C++20 wrapper in static and shared clients. Only native platform support and shared storage are required at runtime.

## Requirements

### Requirement: Independent client distribution

The installed CMake package SHALL expose logweaver::client and both public headers. A client-only build with daemon and tests disabled requires no SQLite, GoogleTest or query module. The shared library exposes the initialization and write functions through the C ABI. Static consumers must link the C++ runtime.

#### Scenario: Client-only build

- **WHEN** the client is built and installed with daemon and testing disabled
- **THEN** a downstream CMake project can link the client without providing SQLite

### Requirement: Stable client boundary

Both APIs SHALL support optional initialization and synchronous writes, contain exceptions and return equivalent statuses. The C ABI uses byte severity (TRACE 0 through FATAL 6), 32-bit signed status and pointer/byte-length pairs. Keep tag, message, format and blob readable through return. Embedded zeros and empty values are preserved. Invalid public severity, null pointers with nonzero lengths and unrepresentable field lengths SHALL fail before lazy initialization.

#### Scenario: Binary event

- **WHEN** a C caller supplies a three-byte message containing a zero, empty format and binary attachment
- **THEN** inspection of the stored record shows all bytes after a successful write

#### Scenario: Reserved severity

- **WHEN** a caller submits system or an unknown level
- **THEN** invalid_argument is returned without opening storage

#### Scenario: Oversized field

- **WHEN** a tag length exceeds 65535
- **THEN** record_too_large is returned even when no storage exists

#### Scenario: Recompile clients

- **WHEN** clients switch from the previous numeric severity order
- **THEN** callers must rebuild against the new public C constants, including C++ clients, while status codes remain unchanged

### Requirement: Process lifetime and failures

The first valid write or explicit initialization SHALL establish one thread-safe default client per loaded client instance. Failure permits retry. Success keeps metadata and storage alive through static destruction. Callers must keep the library loaded. Configuration, storage, platform, allocation, overflow and unexpected failures are reported via distinct status categories. A successful write acknowledges local insertion only.

#### Scenario: Concurrent first use

- **WHEN** several threads write to the same uninitialized client
- **THEN** one successful initialization serves the threads and each successful write receives its own counter

#### Scenario: Retry

- **WHEN** initial configuration parsing fails and the file is corrected
- **THEN** the first call reports configuration_error and a later initialization can succeed

#### Scenario: Late logging

- **WHEN** an earlier-created static object logs during destruction
- **THEN** the initialized mapping remains usable even if environment settings changed

### Requirement: Normal write path

After initialization a normal write SHALL use cached process ID, host, executable name and page size, sample native thread ID and boot-relative nanoseconds, then use the current time base under the storage lock. Before locking it SHALL touch each nonempty caller range at page-size intervals from byte zero and at its last byte. This does not validate pointers. The normal path needs no heap allocation, lifecycle lock, database or daemon call.

#### Scenario: Unaligned input

- **WHEN** a nonempty input extends into a final partly covered page
- **THEN** the final byte is touched before the mutex is acquired

#### Scenario: Partition too small

- **WHEN** an otherwise representable event exceeds its routed ring capacity
- **THEN** the client returns record_too_large

#### Scenario: Unhealthy storage

- **WHEN** insertion detects a damaged required link
- **THEN** the write reports storage_error and requests recovery on next access

### Requirement: POSIX prefork use

A single-threaded initialized parent may fork between calls with no storage lock held. The POSIX child handler SHALL refresh the cached PID while retaining the mapping and shared counter through repeated and nested forks. Registration failure SHALL report platform_error and allow retry. Neither client call is supported in a child of a multithreaded fork before successful exec.

#### Scenario: Nested fork

- **WHEN** parent, child and grandchild log through one inherited mapping
- **THEN** each event carries its writer PID and counters share one order

#### Scenario: Handler unavailable

- **WHEN** registration fails during initialization
- **THEN** the client does not publish a successful initialization

### Requirement: Supported representation

The client SHALL support 32-bit and 64-bit applications subject to local window limits. Compilation SHALL require eight-bit bytes and the fixed-width integers used by the API and format.

#### Scenario: Unsupported representation

- **WHEN** a target lacks a required fixed-width integer
- **THEN** compilation fails with a diagnostic

### Requirement: Client failure isolation

Given valid, stable, readable input ranges through return and stable accessible storage, the client SHALL complete the operation correctly or return its error. It SHALL keep internal diagnostics local and best effort, without external output, recursion, signal changes or a new recovery request for reporting.

#### Scenario: Interrupted append link

- **WHEN** the next append needs an inconsistent tail link
- **THEN** the client returns storage_error without publishing or reserving and marks recovery for the next owner
- **AND** the next writer repairs before appending, retaining complete survivors and counting any successful SYSTEM report in sequence

#### Scenario: Unavailable diagnostic

- **WHEN** an internal diagnostic cannot be prepared or inserted
- **THEN** the client preserves the underlying result and releases ownership without waiting for external reporting

### Requirement: Source clock sampling

After initialization writers SHALL use only the published schedule and event UTC under existing ownership. No calendar calls, waits for freshness, allocation, extra locks, refresh or per-miss reports are permitted.

#### Scenario: Offset unavailable

- **WHEN** the schedule does not cover an event, even after long inactivity
- **THEN** the event is logged with offset -32768

#### Scenario: Successful first write

- **WHEN** explicit initialization or a lazy first valid call creates the shared client
- **THEN** initialization may prepare its first schedule before locking and later calls use only mapped metadata even after long inactivity
