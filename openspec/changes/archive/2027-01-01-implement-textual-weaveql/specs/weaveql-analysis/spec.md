## MODIFIED Requirements

### Requirement: Symbol resolution and event dependence

Analysis SHALL resolve severity names to typed constants and compare identifiers without ASCII case distinctions. External parameters, LET and NOW share one namespace. Reject conflicts and retain original diagnostic spelling. NOW remains symbolic. A field or query depends on events. Operations and chains inherit dependence from any operand and references inherit it transitively from resolved bindings. Scalar reduction of event data retains dependence.

#### Scenario: Independent calculation

- **WHEN** a binding uses a later binding based on NOW and a duration
- **THEN** its timestamp can establish scope

#### Scenario: Hidden query

- **WHEN** a timestamp binding uses the minimum of a bound event time collection through an alias
- **THEN** it remains event-dependent

#### Scenario: Unknown constant

- **WHEN** a named constant is FOREVER or otherwise unknown
- **THEN** unknown_constant identifies the name

#### Scenario: Reserved names

- **WHEN** an external parameter or binding declares Now
- **THEN** analysis rejects the conflict with NOW
