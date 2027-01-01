# Storage recovery Specification

## Purpose

Recover after interrupted publication, owner death and damaged v8 bytes. These guarantees concern recoverable local state, without a promise of surviving arbitrary power loss or total destruction.

## Requirements

### Requirement: Identity and configuration authority

Repair SHALL retain the storage UUID. It may restore one damaged replica from the other and select a newer clock generation only for compatible identities and configuration fingerprints. Conflicting identities, missing trustworthy identity or recognized unsupported versions including v6 prevent recovery. If neither partition copy is usable, supplied original sizes and a surviving, supplied or default all-zero mapping must reproduce the bound configuration generation and checksum.

#### Scenario: Edge overwritten

- **WHEN** one end of storage is destroyed while the other metadata copies remain valid
- **THEN** the intact copies permit reconstruction under the original UUID

#### Scenario: Both tables lost

- **WHEN** the proposed fallback has the correct total but a different partition fingerprint
- **THEN** repair rejects it

#### Scenario: No identity

- **WHEN** both UUID-bearing copies are invalid
- **THEN** repair fails without inventing a UUID

### Requirement: Physical reconstruction

Repair SHALL preserve healthy rings and rebuild damaged rings independently from complete, structurally decodable, positive-counter, CRC-valid records. Mutable link damage alone does not disqualify a payload. Accepted frames exclude their interiors from the scan. Survivors must form one strictly increasing sequence after rotation. Repair rebuilds reciprocal links and skips damaged frames without packing away holes.

#### Scenario: Broken adjacent links

- **WHEN** a valid payload loses both mutable links
- **THEN** recovery can relink it with its surviving neighbors

#### Scenario: Embedded record

- **WHEN** a valid event contains another encoded record inside its blob
- **THEN** scanning the accepted outer frame does not add the inner bytes as an event

#### Scenario: Ambiguous order

- **WHEN** accepted candidates repeat a counter or require two rotations
- **THEN** repair fails instead of choosing an arbitrary order

#### Scenario: Local damage

- **WHEN** a bad CRC separates valid records in ring A and B is healthy
- **THEN** A retains a traversable hole and B retains its own history

### Requirement: Monotonic restart and bounded repair

Recovery SHALL preserve the maximum available reservation, ring watermark and surviving counter, including pending publications. It must restore agreeing replicas and validate the result. Interrupted repair must remain retryable. The low-level recovery path uses no heap. Exhausting a bounded CRC scan SHALL NOT authorize erasing a ring. Collection repair retries exhaustively with at most quadratic worst-case byte processing.

#### Scenario: Lost tail

- **WHEN** the highest surviving event is 9 and a valid pending state reserved 12
- **THEN** the next normal reservation exceeds 12 even across another interrupted repair

#### Scenario: Overlapping candidates

- **WHEN** a normal scan exhausts its CRC budget before reaching a valid record
- **THEN** the collection retries the search and retains the recoverable record

#### Scenario: Healthy input

- **WHEN** repair is repeated on a validated ring
- **THEN** its bytes and counter remain unchanged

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

### Requirement: Independent repair output

The caller SHALL provide any repair details in a writable span independent of storage, fallback inputs and other preserved data for the duration of repair. Repair SHALL retain no reference to the span.

#### Scenario: Short detail array

- **WHEN** there are more rings than detail slots
- **THEN** repair completes for all rings and populates only the supplied slots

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

### Requirement: Isolated schedule failures

Recovery SHALL exclude the optional schedule from partition and record validity. Only the daemon or an initializer may replace its contents under storage ownership. Surviving records keep their offset bytes and CRC.

#### Scenario: Unavailable schedule during repair

- **WHEN** a repair finds an intact event and an inconsistent offset schedule
- **THEN** the repaired event retains its original source minutes
