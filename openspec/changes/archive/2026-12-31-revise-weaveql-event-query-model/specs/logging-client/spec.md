## MODIFIED Requirements

### Requirement: Stable client boundary

Both APIs SHALL support optional initialization and synchronous writes, contain exceptions and return equivalent statuses. The C ABI uses byte severity (TRACE 0 through FATAL 6), 32-bit signed status and pointer/byte-length pairs. Keep tag, message, format and blob readable through return. Embedded zeros and empty values are preserved. Invalid public severity, null pointers with nonzero lengths and unrepresentable field lengths SHALL fail before lazy initialization.

#### Scenario: Binary event

- **WHEN** a C caller supplies a three-byte message containing a zero, empty format and binary attachment
- **THEN** inspection of the stored record shows all bytes after a successful write

#### Scenario: Reserved severity

- **WHEN** a caller submits system or an unknown level
- **THEN** invalid_argument is returned without opening storage

#### Scenario: Oversized field

- **WHEN** a tag length exceeds 65535
- **THEN** record_too_large is returned even when no storage exists

#### Scenario: Recompile clients

- **WHEN** clients switch from the previous numeric severity order
- **THEN** callers must rebuild against the new public C constants, including C++ clients, while status codes remain unchanged
