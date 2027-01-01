## MODIFIED Requirements

### Requirement: Portable record framing

A record SHALL use a 103-byte little-endian fixed header requiring no alignment followed immediately by hostname, process, tag, message, format and blob in that order. The lengths count bytes without terminators or alignment padding.

#### Scenario: Empty fields

- **WHEN** all variable fields are empty and exactly 103 bytes are available
- **THEN** encoding succeeds and the next free byte is at offset 103

### Requirement: Fixed header offsets

Fields SHALL be unsigned unless marked.

| Byte | Width | Field |
| --- | --- | --- |
| 0 | 8 | ASCII LGWVREC followed by version byte 8 |
| 8 | 4 × 8 | previous distance, its bitwise complement, next distance, its complement |
| 40 | 4 | payload CRC |
| 44 | 5 × 8 | counter, time base, monotonic ns, PID, TID |
| 84 | 2 × 4 | message length, blob length |
| 92 | 4 × 2 | hostname, process, tag and format lengths |
| 100 | 1 | severity |
| 101 | 2 | signed UTC offset in minutes |

#### Scenario: Unaligned record

- **WHEN** a message containing an embedded zero and a binary attachment are stored at an odd address
- **THEN** decoding preserves the exact lengths and all bytes

#### Scenario: Unsupported frame

- **WHEN** the signature identifies an earlier version including v7 or the declared body exceeds the input
- **THEN** decoding returns no record

#### Scenario: Ascending severity

- **WHEN** each level is encoded and decoded in version 8
- **THEN** byte 100 carries its ascending code and the original CRC covers it
