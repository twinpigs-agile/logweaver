## ADDED Requirements

### Requirement: Independent source calendar

Source-local conditions SHALL require a separate mandatory lower time bound. local_time denotes the original absolute instant when known. Use its source offset for date or time-of-day projection, including inside comparisons and nested selections. Propagate missing offsets as NULL.

#### Scenario: Distinct days

- **WHEN** two events coincide but have different local dates
- **THEN** time is equal and local_time.date may differ
