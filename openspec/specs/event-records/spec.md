# Event records Specification

## Purpose

Define the self-contained v7 event bytes shared by storage, readers and copied records. Storage UUID and ring number belong to the enclosing storage context.

## Requirements

### Requirement: Event identity and order

Each stored event SHALL retain its own severity, origin (host, process, PID and TID), time base, boot-relative monotonic nanoseconds, tag, message, format and blob. Within a storage UUID the allocated counter identifies the event and orders writes. Ring navigation SHALL treat both time fields as opaque. Severity codes 0 through 7 denote trace, debug, info, warning, error, critical, fatal and system respectively.

#### Scenario: Time moves backwards

- **WHEN** a debug event follows a trace event in the same ring with a smaller time value
- **THEN** the higher counter still comes later and the levels remain distinct

#### Scenario: Unknown severity

- **WHEN** a record carries severity byte 8
- **THEN** structural decoding rejects it even with a matching payload checksum

### Requirement: Portable record framing

A record SHALL use a 101-byte little-endian fixed header requiring no alignment followed immediately by hostname, process, tag, message, format and blob in that order. The lengths count bytes without terminators or alignment padding.

#### Scenario: Empty fields

- **WHEN** all variable fields are empty and exactly 101 bytes are available
- **THEN** encoding succeeds and the next free byte is at offset 101

### Requirement: Fixed header offsets

The header SHALL use these unsigned fields at fixed byte offsets.

| Byte offset | Width in bytes | Content in order |
| --- | --- | --- |
| 0 | 8 | ASCII LGWVREC followed by version byte 7 |
| 8 | 4 × 8 | previous distance, its bitwise complement, next distance, its complement |
| 40 | 4 | payload CRC |
| 44 | 5 × 8 | counter, time base, monotonic ns, PID, TID |
| 84 | 2 × 4 | message length, blob length |
| 92 | 4 × 2 | hostname, process, tag and format lengths |
| 100 | 1 | severity |

#### Scenario: Unaligned record

- **WHEN** a message containing an embedded zero and a binary attachment are stored at an odd address
- **THEN** decoding preserves the exact lengths and all bytes

#### Scenario: Unsupported frame

- **WHEN** the signature identifies an earlier version including v6 or the declared body exceeds the input
- **THEN** decoding returns no record

#### Scenario: Ascending severity

- **WHEN** each level is encoded and decoded in version 7
- **THEN** byte 100 carries its ascending code and the original CRC covers it

### Requirement: Safe serialization and borrowing

Encoding SHALL reject unrepresentable lengths, total size overflow, insufficient space and input overlap with the output record before writing. Decoding SHALL bind exactly one complete record, borrowing its bytes without allocation. The caller must keep the bytes alive and unchanged for all derived views.

#### Scenario: Adjacent frames

- **WHEN** two complete records are supplied together
- **THEN** the first raw view ends exactly where the second starts and its field views point into the input

#### Scenario: Length overflow

- **WHEN** a tag has 65536 bytes
- **THEN** encoding fails without truncating it or changing the destination

#### Scenario: Overlapping input

- **WHEN** an attachment occupies part of the intended record destination
- **THEN** encoding fails without overwriting the attachment

### Requirement: Independent integrity checks

CRC-32/ISO-HDLC SHALL cover bytes from the counter at offset 44 through the last payload byte. Structural decoding alone SHALL NOT certify CRC or links. Full record integrity additionally requires both distance/complement pairs to agree. Target and reciprocal checks belong to [ring storage](../ring-storage/spec.md).

#### Scenario: Relink a survivor

- **WHEN** both copies of a distance are updated consistently
- **THEN** the event CRC is unchanged and the payload still verifies

#### Scenario: Damaged link

- **WHEN** only one bit of a link complement changes
- **THEN** payload verification succeeds but record integrity fails

#### Scenario: Damaged message

- **WHEN** a byte in a structurally valid message changes
- **THEN** the record can still be read but payload verification fails
