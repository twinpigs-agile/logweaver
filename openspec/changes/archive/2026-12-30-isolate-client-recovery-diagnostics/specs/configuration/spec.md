# Spec Delta

## MODIFIED Requirements

### Requirement: New storage settings

On default creation absent `logweaver.conf` SHALL select rings 0–5 of 1, 4, 8, 16, 32 and 64 MiB, with routes 0, 1, 1, 2, 3, 4, 5, 5 in [severity order](../../../../../specs/event-records/spec.md). Require one `[buffers]` and `[routing]` in either order. Indices must form a nonempty sequence from zero. Ring sizes include headers (minimum 221 bytes). Units are bytes or binary K/M/G. Totals include metadata and must fit size_t, ptrdiff_t, INT64_MAX and file limits. Every lowercase severity needs one defined index.

#### Scenario: Shared ring

- **WHEN** all levels route to a single buffer of 1M
- **THEN** creation uses one 1048576-byte ring

#### Scenario: Invalid partition

- **WHEN** index 1 is missing between 0 and 2, a size is 220 bytes or a severity has no route
- **THEN** creation fails without publishing the file
