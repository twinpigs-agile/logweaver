# Packed record batches Specification

## Purpose

Copy a bounded chronological prefix from one [live ring](../ring-reading/spec.md) to independent caller-owned bytes for later processing.

## Requirements

### Requirement: Byte and record limits

While writers are excluded, packed extraction SHALL copy only entire records after the cursor in order, stopping at either limit. It reports bytes, records, last counter, updated original-ring cursor, error and whether a limit left more records. No complete copy means zero last counter and unchanged cursor. Only a first-record size failure reports nonzero required bytes.

#### Scenario: Partial fit

- **WHEN** two unread records occupy 110 and 130 bytes with a 239-byte destination
- **THEN** only 110 bytes are copied, the first cursor is reported, more is true and required bytes is zero

#### Scenario: First record too large

- **WHEN** a positive limit permits the first 130-byte record but only 129 bytes are available
- **THEN** buffer_too_small reports 130 required bytes and more, leaving the destination and cursor untouched

#### Scenario: Probe

- **WHEN** the record limit is zero and unread data exists
- **THEN** the operation succeeds with more set and no copied bytes

#### Scenario: Structural error

- **WHEN** a forward copy discovers a malformed frame after copying a complete prefix
- **THEN** the error and counts identify only the readable prefix

### Requirement: Packed copy cost and isolation

Extraction SHALL reject destination overlap with the source ring, leave the source untouched and preserve original record bytes, including links. It omits gaps and coalesces contiguous runs without allocation or payload CRC checks. A backward counter search finding a fitting suffix in at most two runs SHALL copy directly without a second walk.

#### Scenario: Wrap

- **WHEN** the unread suffix fits in two physical runs separated by wrap padding
- **THEN** two transfers concatenate just the records in chronological order

#### Scenario: Overlapping destination

- **WHEN** the destination aliases the ring even on a caught-up request
- **THEN** overlapping_source is returned before writing

### Requirement: Independent batch validation

A batch SHALL borrow exactly the copied prefix. Its forward range uses serialized lengths and ignores original distances. Malformed framing stops iteration with an error. Explicit validation additionally requires CRCs and strictly increasing positive counters. The caller must keep the batch bytes stable for all borrowed views.

#### Scenario: Source reused

- **WHEN** the original ring is overwritten after copying records separated by holes
- **THEN** both packed records remain readable and the original gap lengths are irrelevant

#### Scenario: Truncated last record

- **WHEN** the batch ends one byte before a required payload ends
- **THEN** only earlier records iterate and validation reports corrupted_record

#### Scenario: Wrong checksum

- **WHEN** a copied body byte is damaged
- **THEN** framing may succeed but explicit validation fails

### Requirement: Independent packed destination

Callers SHALL supply writable output separate from the complete original storage. Batch iterators, records and fields SHALL borrow only the live unchanged copied prefix, independently of the original mapping.

#### Scenario: Source reused

- **WHEN** a source ring changes after a successful packed copy
- **THEN** the unchanged copied prefix remains available for validation and traversal in original order
