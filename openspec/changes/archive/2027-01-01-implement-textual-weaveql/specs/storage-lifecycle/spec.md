## MODIFIED Requirements

### Requirement: Local file extent

Creation and opening SHALL enforce the complete storage window limit before file creation or mapping and before narrowing the length. Only version 8 is supported during pre-release development. Opening a recognized unsupported version SHALL return unsupported_version without repair, reformatting, deletion or conversion. V8 offsets and counters SHALL retain their serialized widths across applications. Sharing requires compatible synchronization and a representable window for each participant.

#### Scenario: Existing file too large for this application

- **WHEN** the file length exceeds the local difference or file representation limit
- **THEN** opening fails without modifying the file, mapping its contents or attempting repair

#### Scenario: Previous encoding

- **WHEN** a version 7 file is opened with version 8 storage
- **THEN** opening fails with unsupported_version without changing any original bytes

## ADDED Requirements

### Requirement: Initial system timezone

Storage creation and opening SHALL prepare initial intervals outside the lock. Under ownership recheck existing coverage and keep an already current schedule. Failure to acquire offsets SHALL be nonfatal.

#### Scenario: Concurrent opening

- **WHEN** another process publishes current information before the opener acquires storage
- **THEN** the opener keeps the published intervals
