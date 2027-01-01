## ADDED Requirements

### Requirement: Integer bit operations and unary plus

Unary plus SHALL preserve numeric and duration values. Bitwise operations SHALL accept integers only, propagate NULL and operate on signed 64-bit patterns. Shifts outside 0 through 63 return NULL. Right shift sign-extends and left shift discards high bits.

#### Scenario: Invalid shift

- **WHEN** the count is 64
- **THEN** the expression evaluates to NULL

### Requirement: Comparison-local NOCASE

NOCASE SHALL affect only the marked comparison, membership or text match, including textual tuple components. Reject modifiers without any textual comparison. Preserve numeric precision, source alignment and NULL propagation.

#### Scenario: Text tuple

- **WHEN** hostname and PID membership uses NOCASE
- **THEN** case handling applies only to hostname and the integer comparison remains exact
