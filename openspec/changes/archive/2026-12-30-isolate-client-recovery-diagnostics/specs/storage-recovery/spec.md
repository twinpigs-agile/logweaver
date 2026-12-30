# Spec Delta

## MODIFIED Requirements

### Requirement: Recovery diagnostics

After actual repair under existing ownership, storage SHALL attempt a non-evicting SYSTEM report with available reason, affected rings, counts (available, recovered, discarded or unknown), restoration flags and counter change. Preparation and insertion failures SHALL remain contained. The client SHALL silently drop unavailable reports without external fallback, recursion, further recovery or changing the original result or release of ownership. Failed repairs SHALL propagate.

#### Scenario: Writer discovers corruption

- **WHEN** the next writer repairs a damaged ring with room for the report
- **THEN** a system event describes the recovery before ordinary access continues

#### Scenario: Tiny system ring

- **WHEN** the recovery report cannot fit without eviction
- **THEN** the client preserves survivors and the counter without external output or a new recovery request

#### Scenario: Failed repair

- **WHEN** a client cannot restore the collection identity
- **THEN** it returns the underlying failure silently and releases ownership with recovery still required

#### Scenario: Optional details unavailable

- **WHEN** preparation of optional report details fails
- **THEN** repair proceeds and reporting can use a reduced message without changing the result

## ADDED Requirements

### Requirement: Independent repair output

The caller SHALL provide any repair details in a writable span independent of storage, fallback inputs and other preserved data for the duration of repair. Repair SHALL retain no reference to the span.

#### Scenario: Short detail array

- **WHEN** there are more rings than detail slots
- **THEN** repair completes for all rings and populates only the supplied slots
