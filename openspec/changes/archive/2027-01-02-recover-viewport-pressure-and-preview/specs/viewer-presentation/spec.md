## ADDED Requirements

### Requirement: Affordable visible recovery

The owner SHALL reconsider previously pressure-refused visible rows against current count and byte budgets, prefer visible demand and reuse compatible ownership before new retrieval.

#### Scenario: Window shrinks to previously refused rows

- **WHEN** 100 visible bodies with 384 KiB messages fill both standard budgets and the viewport shrinks to the last 16 refused rows
- **THEN** recover all 16 automatically while respecting the ordinary and additional limits

#### Scenario: Stable refusals

- **WHEN** unchanged demand is submitted repeatedly or inspected locally
- **THEN** avoid repeated requests for unaffordable bodies and leave unrelated terminal outcomes closed

### Requirement: Explicit preview and navigation settling

Preview SHALL expose current keys and available immutable bodies without issuing new requests. Rapid motion SHALL replace one monotonic deadline with a configurable delay of 100 ms by default.

#### Scenario: Held drag

- **WHEN** dragging pauses across several loop turns
- **THEN** remain in preview until release, then immediately admit only the latest demand with normal prefetch

#### Scenario: Index changes during rapid motion

- **WHEN** rapid movement resets the deadline and historical or incremental materialization repositions the anchor
- **THEN** preserve suppression and the last movement deadline, allowing explicit completion or settlement at the deadline

#### Scenario: Ordinary navigation

- **WHEN** displaying initial results, scrolling normally, following the tail or jumping explicitly
- **THEN** admit visible misses immediately and suppress neighborhood demand for jump only
