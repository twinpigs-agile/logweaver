## ADDED Requirements

### Requirement: Source offset framing

Insertion SHALL preserve the source minutes in the CRC-covered header for values -1439 through 1439 or -32768. Reject other codes during structural decoding.

#### Scenario: Known UTC

- **WHEN** the source offset is zero
- **THEN** the reader distinguishes it from unavailable metadata
