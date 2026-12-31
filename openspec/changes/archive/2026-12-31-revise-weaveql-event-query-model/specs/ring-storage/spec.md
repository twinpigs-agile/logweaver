## MODIFIED Requirements

### Requirement: Independent metadata protection

Full validation SHALL check v7 signatures, CRCs and consistency of both copies. Each descriptor has a CRC and the table checksum covers the ordered offset/size pairs. Identity metadata binds the UUID and clock to the configuration generation and fingerprint. The two global counter replicas must agree and their generations equal the counter.

#### Scenario: Overlapping descriptor

- **WHEN** a descriptor with a recomputed checksum intrudes into the previous ring
- **THEN** full validation rejects the partition

#### Scenario: Damaged second copy

- **WHEN** one table or global counter copy differs from the valid first copy
- **THEN** the collection fails full validation even if some records remain readable

### Requirement: Representable local windows

The whole contiguous collection SHALL fit the least of the v7, size_t, ptrdiff_t and platform file limits, including INT64_MAX. Calculation SHALL include both sets of headers and descriptors and every ring. Independent byte windows used for differences MUST fit ptrdiff_t within one array. Callers MUST keep borrowed inputs stable and working storage separate from preserved bytes and meet copy primitive overlap rules.

#### Scenario: Exact 32-bit difference bound

- **WHEN** two legal rings and collection overhead total 2147483647 bytes on a conventional 32-bit target
- **THEN** the size calculation accepts the total and rejects one additional byte without allocating either window
