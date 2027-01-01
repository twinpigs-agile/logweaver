## ADDED Requirements

### Requirement: Isolated schedule failures

Recovery SHALL exclude the optional schedule from partition and record validity. Only the daemon or an initializer may replace its contents under storage ownership. Surviving records keep their offset bytes and CRC.

#### Scenario: Unavailable schedule during repair

- **WHEN** a repair finds an intact event and an inconsistent offset schedule
- **THEN** the repaired event retains its original source minutes
