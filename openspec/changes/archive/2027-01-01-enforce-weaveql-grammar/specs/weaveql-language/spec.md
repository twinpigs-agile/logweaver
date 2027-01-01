## ADDED Requirements

### Requirement: Expression grouping boundaries

In programs and standalone expressions the parser SHALL require parentheses around a lower-precedence operand of a tighter operator. Prefix NOT binds below repeated postfix NULL tests and above AND and OR. A comparison, including its optional NOCASE, may be followed by NULL tests or logical operators. Reject a misplaced operator at its source span before type checking. Only ordering operators may chain.

#### Scenario: Logical comparison operands

- **WHEN** a comparison expects its right operand
- **THEN** TRUE = (NOT FALSE) parses and TRUE = NOT FALSE and TRUE = NOT FALSE = FALSE fail at NOT

#### Scenario: Repeated NULL tests

- **WHEN** a filter tests local_time IS NULL IS NOT NULL
- **THEN** the tests apply in sequence and comparing their result requires grouping, as in (local_time IS NULL) = TRUE

#### Scenario: Closed comparison

- **WHEN** arithmetic directly follows a parenthesized IN candidate list or a NOCASE modifier
- **THEN** parsing fails at the arithmetic operator

#### Scenario: Chain direction

- **WHEN** ordering changes direction in 1 < pid > 3
- **THEN** parsing retains both edges and analysis rejects the direction change
