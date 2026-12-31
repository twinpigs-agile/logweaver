## ADDED Requirements

### Requirement: Narrow nested event selections

SQLite SHALL keep logical events complete while avoiding intermediate copies of unrelated attachment and text values for field access. Share FIRST and LAST selections separately by source and operation across aliases in one statement. Preserve order, nested limits, nullable reductions and binary comparisons. Compute requested attachment lengths without carrying the original bytes through the selection.

#### Scenario: Field after reduction

- **WHEN** five events have 4 MiB attachments and a reader allows 64 KiB values with ordinary metadata fitting the limit
- **THEN** selecting PID after FIRST or LAST succeeds and agrees with reducing the projected PID collection

#### Scenario: Shared ordered selection

- **WHEN** several aliases request PID, hostname and severity from the first event of an ordered limited collection
- **THEN** they share one endpoint and omit unused large fields even if LAST is also requested

#### Scenario: Selected attachment

- **WHEN** a nested selection needs only the byte length of a selected attachment
- **THEN** the length is available under the metadata limit and a separate binary comparison under ordinary limits still compares the original bytes

#### Scenario: Missing selection

- **WHEN** SINGLE sees zero or several events or FIRST sees no event
- **THEN** the projected field and its binary length remain NULL
