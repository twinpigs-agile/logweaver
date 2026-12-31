## MODIFIED Requirements

### Requirement: Event identity and order

Each stored event SHALL retain its own severity, origin (host, process, PID and TID), time base, boot-relative monotonic nanoseconds, tag, message, format and blob. Within a storage UUID the allocated counter identifies the event and orders writes. Ring navigation SHALL treat both time fields as opaque. Severity codes 0 through 7 denote trace, debug, info, warning, error, critical, fatal and system respectively.

#### Scenario: Time moves backwards

- **WHEN** a debug event follows a trace event in the same ring with a smaller time value
- **THEN** the higher counter still comes later and the levels remain distinct

#### Scenario: Unknown severity

- **WHEN** a record carries severity byte 8
- **THEN** structural decoding rejects it even with a matching payload checksum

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
