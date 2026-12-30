# Spec Delta

## ADDED Requirements

### Requirement: Representable local windows

The whole contiguous collection SHALL fit the least of the v6, size_t, ptrdiff_t and platform file limits, including INT64_MAX. Calculation SHALL include both sets of headers and descriptors and every ring. Independent byte windows used for differences MUST fit ptrdiff_t within one array. Callers MUST keep borrowed inputs stable and working storage separate from preserved bytes and meet copy primitive overlap rules.

#### Scenario: Exact 32-bit difference bound

- **WHEN** two legal rings and collection overhead total 2147483647 bytes on a conventional 32-bit target
- **THEN** the size calculation accepts the total and rejects one additional byte without allocating either window
