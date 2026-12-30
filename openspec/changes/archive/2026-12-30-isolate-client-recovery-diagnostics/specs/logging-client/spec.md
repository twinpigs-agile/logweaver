# Spec Delta

## ADDED Requirements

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
