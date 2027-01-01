# Configuration and paths Specification

## Purpose

Resolve local configuration and data locations and determine initial storage layout and daemon settings. File publication belongs to [storage lifecycle](../storage-lifecycle/spec.md).

## Requirements

### Requirement: Path precedence

A nonempty `LOGWEAVER_HOME` SHALL supply both directories. Otherwise only `LOGWEAVER_PORTABLE=1` selects `logweaver/` beside the canonical running executable, independent of the working directory, library and build type. Those overrides create a missing directory or fail. Defaults are ProgramData/LogWeaver on Windows, /Library/Application Support/LogWeaver on macOS, and /etc/logweaver for configuration with /var/lib/logweaver for data on Linux.

#### Scenario: Both overrides

- **WHEN** a home and the exact portable flag are set
- **THEN** the home contains configuration and data

#### Scenario: Other truthy value

- **WHEN** home is absent and the portable value is true
- **THEN** system defaults apply

#### Scenario: Portable collision

- **WHEN** a regular file occupies the required portable directory
- **THEN** resolution reports failure

### Requirement: Shared INI syntax

The configuration readers SHALL accept UTF-8 BOM at the beginning, LF or CRLF lines, spaces and tabs around entries, blank lines and comments from the first # or semicolon. Entries require a nonempty key and value separated by an equals sign. Section and key names are case-sensitive. Repeated or unknown sections and settings, embedded NUL, malformed unsigned decimal numbers and overflow SHALL fail parsing with file and line context. Read failures must not silently select defaults.

#### Scenario: Commented entry

- **WHEN** a numeric value is followed by whitespace and a comment
- **THEN** only the numeric part is used

#### Scenario: Invalid entry

- **WHEN** an unsigned setting contains a minus sign or a second definition
- **THEN** the configuration is rejected

### Requirement: New storage settings

On default creation absent `logweaver.conf` SHALL select rings 0–5 of 1, 4, 8, 16, 32 and 64 MiB, with routes 5, 5, 4, 3, 2, 1, 1, 0 in [severity order](../event-records/spec.md). Require one `[buffers]` and `[routing]` in either order. Indices must form a nonempty sequence from zero. Ring sizes include headers (minimum 223 bytes). Units are bytes or binary K/M/G. Totals include metadata and must fit size_t, ptrdiff_t, INT64_MAX and file limits. Every lowercase severity needs one defined index.

#### Scenario: Shared ring

- **WHEN** all levels route to a single buffer of 1M
- **THEN** creation uses one 1048576-byte ring

#### Scenario: Invalid partition

- **WHEN** index 1 is missing between 0 and 2, a size is 220 bytes or a severity has no route
- **THEN** creation fails without publishing the file

#### Scenario: Named routing

- **WHEN** settings assign each severity name a different destination
- **THEN** the persisted mapping indexes destinations from trace through system without changing ring numbering

### Requirement: Daemon settings

At startup `logweaverd.conf` SHALL default to `[database]` driver sqlite, directory database under the data directory, retention_days 0 and maintenance_budget_ms 50, with `[collector]` interval_ms 1000. Missing settings retain defaults. Only sqlite is supported. Relative directories resolve under the data directory, absolute ones as given. Retention accepts unsigned 64-bit days and both millisecond values require 1 through 2147483647.

#### Scenario: Partial override

- **WHEN** only the collection interval is set to 50
- **THEN** the database and retention defaults remain unchanged

#### Scenario: Invalid policy

- **WHEN** the driver is unsupported or the maintenance budget is zero
- **THEN** startup rejects the configuration before readiness

### Requirement: Loopback opt-in

The daemon SHALL default to RPC disabled. Accept only 0 or 1 for enabled under [rpc]. The service requires explicit build support and enabled=1. Unsupported builds SHALL diagnose a requested service and continue collection.

#### Scenario: Defaults

- **WHEN** the RPC section is absent
- **THEN** no query listener starts

#### Scenario: Unsupported address

- **WHEN** the configuration supplies a bind address
- **THEN** ordinary unknown setting validation rejects it

#### Scenario: Feature absent from the build

- **WHEN** enabled=1 is requested from a daemon built without RPC
- **THEN** a diagnostic reports the unavailable service and collection can still persist events
