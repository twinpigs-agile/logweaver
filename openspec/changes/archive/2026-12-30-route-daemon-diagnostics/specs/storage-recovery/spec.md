# Spec Delta

## ADDED Requirements

### Requirement: Independent daemon recovery outcomes

Opening, verifying and acquiring abandoned storage SHALL preserve an unavailable daemon repair report or an unsuppressed failure independently of mapping and formatting lifetimes. Delivery SHALL follow release, precede a subsequent report from the same operation and preserve the original result. The client SHALL never perform secondary delivery.

#### Scenario: Recovery during open

- **WHEN** opening repairs a collection whose SYSTEM ring cannot fit the report
- **THEN** the daemon can report after release even if a later initialization step throws

#### Scenario: Multiple events

- **WHEN** recovery and a subsequent ordinary diagnostic both require fallback
- **THEN** the destination receives the owned recovery outcome first and the ordinary report second

#### Scenario: Excessive recovery text

- **WHEN** a recovery report exceeds the secondary message bound
- **THEN** the copied prefix ends at a complete UTF-8 character with a visible truncation marker
