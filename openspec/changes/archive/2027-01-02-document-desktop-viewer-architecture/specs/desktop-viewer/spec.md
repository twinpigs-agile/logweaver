# Desktop viewer

## Purpose

Define the accepted behavior of the future native graphical viewer over the headless presentation and RPC components. V0.2 specifies future acceptance criteria only.

## ADDED Requirements

### Requirement: Independent viewer processes

Users SHALL be able to start multiple independent viewer processes, each with its own GUI and worker threads, sessions, caches, presentation state and lifecycle. All remain subject to daemon resource limits.

#### Scenario: Shared daemon

- **WHEN** two processes view the same database and one exits
- **THEN** the surviving process can continue its selection and the daemon continues serving and ingesting

#### Scenario: Admission refused

- **WHEN** another instance cannot acquire a connection within service limits
- **THEN** it reports the failure without taking over an existing viewer or terminating its sessions

### Requirement: Independent top-level windows

Each process SHALL support multiple windows across monitors with independent tabs, selection, navigation, layout and Follow Tail state. Compatible consumers can share sessions, a worker, immutable bodies, cache and pending reads. Account for all windows and tabs within process budgets.

#### Scenario: Moving and duplicating

- **WHEN** the user moves a tab to a new or compatible existing window
- **THEN** its logical view survives and stale updates cannot target the previous window
- **AND** duplicating a view instead allows subsequent independent query and position changes

#### Scenario: Slow or closing window

- **WHEN** one window falls behind, becomes inactive or closes during shared retrieval
- **THEN** limit its obsolete work and release unnecessary ownership without making the active window wait for it or cancelling another consumer's delivery

### Requirement: Concurrent workspace persistence

The application SHALL distinguish shared user preferences from independently restorable workspaces, window geometry, toolbar and panel configuration, tabs and view layouts.

#### Scenario: Overlapping saves

- **WHEN** two processes edit different workspaces and exit in reverse order
- **THEN** both workspaces remain recoverable and neither shutdown overwrites the other's unrelated settings or newer defaults

### Requirement: Responsive interaction

The future GUI SHALL handle input and update position independently of connection, validation, execution, index processing, retrieval, recovery and cancellation. GUI work SHALL remain bounded by presentation needs without synchronous waits, nested event loops or long shared critical sections.

#### Scenario: Worker stalls for two seconds

- **WHEN** processing stops for two seconds during a merge, vector reallocation or event request
- **THEN** scrolling, selection, tab switching, editing and layout commands still work with local data or placeholders
- **AND** cancellation, close and shutdown can be initiated before processing resumes

### Requirement: Bounded immutable delivery

The GUI SHALL receive bounded immutable snapshots asynchronously from the worker. Coalesce replaceable demands and snapshots per view, preserve required errors and operation outcomes and reject incompatible history, connection, tab, query, presentation or demand generations.

#### Scenario: Rapid moves during partial loading

- **WHEN** demand changes repeatedly while only some requested events have bodies
- **THEN** pending ownership stays bounded, available keys can appear immediately and a late snapshot cannot replace the newest relevant one

#### Scenario: Reused position

- **WHEN** a tab closes, a query changes during history loading or a database is replaced with one reusing the same IDs
- **THEN** obsolete completions and anchor resolutions cannot change the new view

### Requirement: Virtual chronological table

The desktop SHALL show one fixed-height row per materialized event in ascending (utc_ns, ingestion_id) order. It SHALL preserve accessible keyboard and mouse navigation, focus, range selection and both scroll axes without per-cell widgets, full-result formatting or arbitrary field sorting.

#### Scenario: Large model

- **WHEN** opening one million rows or ten million where supported, scrolling or changing display time
- **THEN** avoid allocating individual row sections, measuring all cells or reformatting the whole result
- **AND** report or safely map unrepresentable row or pixel ranges without wrapping or redirecting selection

#### Scenario: Partial availability

- **WHEN** a range extends beyond the current snapshot while other rows are cached, loading, missing or failed
- **THEN** move immediately, show available fields or timestamps, distinguish unknown positions, pending reads, confirmed absence and errors, and preserve usable cached information on disconnect
- **AND** model reads and painting never initiate retrieval, mutate the cache or wait for the worker

### Requirement: Navigation independent of automatic refresh

The GUI SHALL map gestures to the established headless preview and settlement rules independently of the configurable 500 ms automatic incremental interval.

#### Scenario: Holding a drag

- **WHEN** dragging pauses beyond the rapid input delay and an index update arrives
- **THEN** issue no intermediate body requests and activate only the final viewport immediately on release

#### Scenario: Continuous movement and explicit actions

- **WHEN** rapid wheel or keyboard activity ends
- **THEN** settle once after the configurable quiet period of 100 ms by default, without a new delay for index updates
- **AND** ordinary scrolling, explicit jumps and inspection bypass automatic refresh pacing

#### Scenario: Late insertion during navigation

- **WHEN** arbitrarily late events move a visible selection or the center event used in its absence
- **THEN** restore its signed pixel position within scroll limits unless newer navigation supersedes that demand
- **AND** Follow Tail keeps the newest chronological edge at the bottom

### Requirement: Persistent symbolic layouts

Users SHALL show, hide, drag, resize, save and restore columns per view or saved query and set defaults for new views independently of selection execution. Persist order, visibility and widths by stable symbolic identity.

#### Scenario: Distinct defaults

- **WHEN** a user saves a default, customizes one view and restores the factory layout there
- **THEN** the saved default remains independently applicable and new views use it absent an override, without reissuing the active selection

#### Scenario: Configuration evolution

- **WHEN** records contain unknown or duplicate columns, invalid widths, missing fields or incompatible versions
- **THEN** recover usable settings where possible, offer newly available columns and fall back to a usable layout when necessary

### Requirement: Inspection and filtering

The table SHALL preserve original multiline content for hover and independent non-modal inspection. Application gestures SHALL retain alternative ways to select ranges and individual rows.

#### Scenario: Pinned inspections

- **WHEN** Shift-click opens several inspections and the user scrolls or evicts the bodies
- **THEN** each loaded event remains viewable and copyable and attachment bytes require a separate request

#### Scenario: Condition from a cell

- **WHEN** the user Ctrl-clicks a suitable value
- **THEN** construct or extend a condition from that value without conflating navigation and main predicate semantics

### Requirement: On-demand query editor

The viewer SHALL keep an editable draft separate from the running query and allow application in the current or a new view.

#### Scenario: Diagnostic on a draft

- **WHEN** an edited draft produces diagnostics and the user hides and reopens the editor
- **THEN** preserve the draft and keep the active selection usable independently of analysis and remote validation

### Requirement: Exact clipboard time transfer

Copy Time SHALL write the current lightweight entry's original occurrence time as ISO 8601 UTC text with nine fractional digits and a trailing Z on the system clipboard. Transfer SHALL require no body, shared database, viewer discovery or ongoing synchronization.

#### Scenario: Rounded display and missing payload

- **WHEN** an event with UTC time 2027-01-02T10:35:17.123456789Z has only a key and the view shows milliseconds in another offset
- **THEN** Copy Time writes exactly `2027-01-02T10:35:17.123456789Z` without a body request

#### Scenario: Independent recipients

- **WHEN** a compatible application, tab, window or independent viewer process on another server or database receives the text
- **THEN** it can interpret the same instant without transferring event identity or linking subsequent movement

### Requirement: Explicit time entry

Go to Time from Clipboard and the editable Go to Time... dialog SHALL use the same checked integer conversion and navigation rules. Accept canonical UTC and compatible ISO 8601 timestamps with explicit offsets and up to nine fractional digits. Never infer a missing timezone.

#### Scenario: Explicit offset

- **WHEN** the user supplies `2027-01-02T11:35:17.12+01:00`
- **THEN** use the instant `2027-01-02T10:35:17.120000000Z` irrespective of the query or display offset

#### Scenario: Invalid input

- **WHEN** clipboard or manual input is malformed, lacks a zone, exceeds nanosecond precision or lies outside the signed timestamp range
- **THEN** give clear feedback without changing position or history and allow correction through the dialog

### Requirement: Nearest materialized time

Time navigation SHALL search the materialized chronological index in O(log N) over the full signed nanosecond domain. Preserve the main query, parameters, navigation predicates, execution context, historical watermark, database identity and column layout.

#### Scenario: Exact matches

- **WHEN** several entries have the requested time
- **THEN** choose the first in chronological order by lowest ingestion ID

#### Scenario: Nearest match

- **WHEN** the requested time lies strictly between two chronological entries
- **THEN** choose the closer predecessor or successor without overflow, preferring the earlier event on a tie

#### Scenario: Incomplete history

- **WHEN** the instant is outside a partially materialized range
- **THEN** select the nearest available edge, disclose the limited scope and leave the original query time range unchanged

#### Scenario: Empty history

- **WHEN** no entry is materialized
- **THEN** report that no target is available without moving

#### Scenario: Follow Tail and Back

- **WHEN** a successful explicit time jump interrupts Follow Tail
- **THEN** save the previous position for Back, stop following, select and center the match as bounds permit and request visible bodies without either automatic refresh or rapid motion delay
