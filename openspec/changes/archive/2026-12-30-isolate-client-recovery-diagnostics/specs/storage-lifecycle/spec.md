# Spec Delta

## ADDED Requirements

### Requirement: Local file extent

Creation and opening SHALL enforce the complete storage window limit before file creation or mapping and before narrowing the length. V6 offsets and counters SHALL retain their serialized widths across applications. Sharing requires compatible synchronization and a representable window for each participant.

#### Scenario: Existing file too large for this application

- **WHEN** the file length exceeds the local difference or file representation limit
- **THEN** opening fails without modifying the file, mapping its contents or attempting repair
