## MODIFIED Requirements

### Requirement: Recursive SQL values

The compiler SHALL align comparison operands and membership rows by W1 recursive common types, preserving represented numeric values and tuple presence independently of nullable components. Use adjacent common types for chains. Keep logical positions in lists and reductions.

#### Scenario: Compatible absent components

- **WHEN** ((1,2),5,NULL) is compared for equality or membership against (NULL,5,(7,8))
- **THEN** the result and its negation are unknown

#### Scenario: Known difference

- **WHEN** ((1,2),3) is compared with (NULL,4)
- **THEN** equality is false and inequality is true

#### Scenario: Composite presence

- **WHEN** a list contains an absent tuple followed by a tuple of NULLs
- **THEN** FIRST is absent, LAST is present and extrema skip only the absent tuple

## ADDED Requirements

### Requirement: Numeric storage and calculation

SQLite SHALL retain INTEGER and REAL operands for comparison and membership through VALUES, bindings, projections and event collections. FIRST, LAST, SINGLE, MIN and MAX SHALL retain the selected numeric value. Perform arithmetic promotion at calculation. SUM follows the logical numeric element kind and AVG returns real. Keep the established empty and NULL behavior.

#### Scenario: Equivalent membership

- **WHEN** integer 9007199254740993 and real 9007199254740992.0 are compared as scalars, nested tuples or via singleton membership
- **THEN** equality and membership are false in both directions

#### Scenario: Candidate order

- **WHEN** the candidates are integer 9007199254740993 and real 1.5 in either order
- **THEN** integer 9007199254740993 matches and real 9007199254740992.0 does not match

#### Scenario: Selection versus arithmetic

- **WHEN** FIRST selects integer 9007199254740993 from a mixed numeric list
- **THEN** comparison preserves that integer and subsequent real arithmetic uses the promoted value
