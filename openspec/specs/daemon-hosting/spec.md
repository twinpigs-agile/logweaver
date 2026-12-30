# Daemon hosting Specification

## Purpose

Control logweaverd per resolved storage path. Readiness describes the application and control channel, independently of temporary database availability.

## Requirements

### Requirement: Command and instance contract

The host SHALL support --foreground, --daemon, --status, --stop, --help and --version. Help and version avoid opening storage. A storage admits one running instance. Status checks readiness and successful stop acknowledges a request. Exit codes are 0 success, 1 failure, 2 usage, 3 no running instance and 4 duplicate launch.

#### Scenario: Independent instances

- **WHEN** one storage is active and a second launch uses another home
- **THEN** both may run but a second owner of the first storage exits with 4

#### Scenario: Forced termination

- **WHEN** the running instance dies without graceful shutdown
- **THEN** the OS releases instance ownership and a new launch can succeed

#### Scenario: No active instance

- **WHEN** status or stop targets a stopped instance
- **THEN** the command returns 3 without creating events.lw

#### Scenario: Bad arguments

- **WHEN** an unknown option is supplied
- **THEN** usage is reported with exit code 2

### Requirement: Native hosting and readiness

Without arguments the executable SHALL run in the foreground unless started by Windows SCM. Background launch waits for startup success or failure. POSIX detachment precedes application initialization. Windows standalone background mode SHALL avoid a console and use a dedicated readiness pipe independent of standard streams. Storage and configuration failures are fatal before readiness.

#### Scenario: Noisy background child

- **WHEN** Windows background startup writes arbitrary diagnostics
- **THEN** readiness follows the startup pipe alone

#### Scenario: Broken storage

- **WHEN** the selected storage cannot be opened or repaired
- **THEN** the background launcher reports failure rather than readiness

### Requirement: Unified graceful stop

POSIX SIGINT, SIGTERM and the protected control FIFO, Windows standalone console interrupts and named stop event, and service stop or shutdown SHALL request graceful termination. The application thread handles shutdown, interrupts the interval wait and starts no final pass. A running pass may finish. Lifecycle SYSTEM diagnostics are best effort and storage outlives diagnostics and collection components.

#### Scenario: Long wait

- **WHEN** a stop request arrives during a long collection interval
- **THEN** the daemon exits promptly without another collection pass

#### Scenario: Small diagnostic ring

- **WHEN** a lifecycle message cannot be recorded
- **THEN** startup and graceful exit can still succeed

#### Scenario: Foreign control file

- **WHEN** a regular file occupies the expected POSIX FIFO name
- **THEN** the daemon does not replace it or send control data to it

### Requirement: Collection and outage scheduling

After successful connection the application thread SHALL collect immediately, run [maintenance](../event-retention/spec.md) after successful collection and wait the configured interval between passes. On a transient database failure including initial connection failure it SHALL disconnect, wait the interval, reopen and restore checkpoints. It attempts one outage diagnostic per episode and one recovery diagnostic after a successful cycle. Unresolved consistency failures stop synchronization.

#### Scenario: Database initially inaccessible

- **WHEN** storage and settings are healthy but SQLite cannot open
- **THEN** the daemon can become ready and retries after the interval

#### Scenario: Repeated outage

- **WHEN** several attempts fail before a complete successful cycle
- **THEN** one unavailable and one recovered report are attempted

#### Scenario: Fatal consistency error

- **WHEN** checkpoint verification detects a conflicting identity during startup
- **THEN** startup fails without an outage retry loop
