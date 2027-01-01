## 1. Implementation

- [x] 1.1 Replace publication and lifecycle timers with bounded event-driven signals.
- [x] 1.2 Separate tab ranges, cancellation, retry and viewer refresh. Space automatic starts by a configurable interval of 500 ms by default.
- [x] 1.3 Add viewport ordering, bounded shared cache and selective subdivision.

## 2. Verification

- [x] 2.1 Verify concurrent delivery, recovery, cache and publication scenarios, including sustained advances and late refresh starts with a synthetic clock.
- [x] 2.2 Measure viewer work, idle behavior and delivery and run the regression matrix.
- [x] 2.3 Update documentation and verify links, decisions, specifications and bundles.
