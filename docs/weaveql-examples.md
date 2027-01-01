# WeaveQL by example

Each block is one complete program. Start with the time window, add conditions,
then use a nested query when you need a second set of events. The [language
reference](weaveql-language.md) explains each operator. Example 5 needs three
external inputs. The rest use only built-in names and event fields.

## Reading the results

The functional test executes every block with NOW at 2026-12-01 10:00 UTC
and execution offset zero. It checks exact ingestion IDs in ascending order.
For example 5 the caller supplies period (Duration, 24 hours), host (text,
server01) and level (Severity, error). Variable names in the C++ API omit
the dollar sign.

| ID | UTC instant | Source minutes | Host | PID | Severity | Message |
| --- | --- | ---: | --- | ---: | --- | --- |
| 1 | Dec 1 09:00 | 120 | server01 | 23 | error | Timeout connecting |
| 2 | Dec 1 09:30 | −300 | server02 | 24 | info | Retry |
| 3 | Dec 1 10:00 | 0 | server01 | 23 | fatal | Disk failure |
| 4 | Nov 30 23:30 | 120 | server02 | 24 | warning | OK |
| 5 | Dec 1 00:15 plus 1 ns | unknown | server03 | 25 | debug | ok |

The fourth event comes from Collector, the rest from app. Each has a three-byte
raw attachment. Nested ordering chooses the matching rows. Delivery order still
follows ingestion, so the earliest event by UTC is fourth in this fixture.
A lower bound alone allows events later than NOW. Add an upper bound to
exclude them.

## 1. Recent errors

```weaveql
time >= $NOW - 1h
AND severity >= @error
```

Matches 1, 3.

## 2. December business hours in the selected offset

```weaveql
@2026-12-01 <= time < @2027-01-01
AND @09:00 <= time < @18:00
```

Matches 1, 2, 3.

## 3. Find peers of the latest 100 errors

```weaveql
LET $errors = {
    severity >= @error
    ORDER BY time DESC
    LIMIT 100
};
time >= $NOW - 24h
AND (hostname, pid) IN $errors.(hostname, pid)
```

Matches 1, 3.

## 4. Search ninety minutes of messages

```weaveql
LET $period = 1h30m;
time >= $NOW - $period
AND message CONTAINS 'timeout' NOCASE
```

Matches 1.

## 5. Reuse a filter with caller inputs

```weaveql
time >= $NOW - $period
AND hostname = $host
AND severity >= $level
```

Matches 1, 3.

## 6. Overnight work outside the collector and viewer

```weaveql
time >= $NOW - 7d
AND (time >= @23:00 OR time < @06:00)
AND process NOT IN ('collector', 'viewer') NOCASE
```

Matches 5.

## 7. Use both keys from the newest error

```weaveql
LET $errors = {
    severity >= @error
    ORDER BY time DESC
    LIMIT 10
};
time >= $NOW - 1d
AND hostname = FIRST($errors).hostname
AND pid = FIRST($errors).pid
```

Matches 1, 3.

## 8. Business hours on the clock of each source

```weaveql
time >= $NOW - 7d
AND @09:00 <= local_time < @18:00
```

Matches 1, 3.

## 9. First of December at each source

```weaveql
time >= $NOW - 7d
AND local_time.date = @2026-12-01
```

Matches 1, 2, 3, 4.

## 10. Hosts two hours east of UTC

```weaveql
time >= $NOW - 24h AND utc_offset = 120
```

Matches 1, 4.

## 11. Find missing clock metadata

```weaveql
time >= $NOW - 24h AND utc_offset IS NULL
```

Matches 5.

## 12. Known UTC sources only

```weaveql
time >= $NOW - 1d AND utc_offset = 0
```

Matches 3.

## 13. Distinguish missing from known offsets

```weaveql
time >= $NOW - 1d AND local_time.tod IS NOT NULL
```

Matches 1, 2, 3, 4.

## 14. Explicit UTC interval with an exclusive end

```weaveql
@2026-12-01T09:00Z <= time < @2026-12-01T11:00+01:00
```

Matches 1, 2.

## 15. One instant at nanosecond resolution

```weaveql
time >= $NOW - 1d AND time = @2026-12-01T00:15:00.000000001Z
```

Matches 5.

## 16. Trace one host regardless of capitalization

```weaveql
time >= $NOW - 1d AND hostname = 'SERVER02' NOCASE
```

Matches 2, 4.

## 17. Distinguish exact case

```weaveql
time >= $NOW - 1d AND message LIKE '%timeout%'
```

No matches.

## 18. Filter a standard message prefix

```weaveql
time >= $NOW - 1d AND message STARTS WITH 'retry' NOCASE
```

Matches 2.

## 19. Suppress successful messages

```weaveql
time >= $NOW - 1d AND message NOT ENDS WITH 'ok' NOCASE
```

Matches 1, 2, 3.

## 20. Check a message code by character position

```weaveql
time >= $NOW - 1d AND SUBSTRING(message, 1, 4) = 'Disk'
```

Matches 3.

## 21. Keep named levels only

```weaveql
time >= $NOW - 1d AND severity IN [@warning, @fatal]
```

Matches 3, 4.

## 22. Select a host and process pair

```weaveql
time >= $NOW - 1d AND (hostname, pid) IN (('server01', 23), ('server03', 25))
```

Matches 1, 3, 5.

## 23. Narrow to a range of process IDs

```weaveql
time >= $NOW - 1d AND 25 > pid >= 24
```

Matches 2, 4.

## 24. Check the low byte of a record checksum

```weaveql
time >= $NOW - 1d AND (record_crc & 0xFF) = 0b1111_1111
```

Matches 1, 2, 3, 4, 5.

## 25. Verify a known test attachment

```weaveql
time >= $NOW - 1d AND format = 'raw' AND blob = X'0001FF'
```

Matches 1, 2, 3, 4, 5.

## 26. Find small attachments without testing content

```weaveql
time >= $NOW - 1d AND 0 < LENGTH(blob) <= 64
```

Matches 1, 2, 3, 4, 5.

## 27. Limit a nested selection with a second sort key

```weaveql
time >= $NOW - 1d AND counter IN {ORDER BY severity DESC, time ASC LIMIT 2}.counter
```

Matches 1, 3.

## 28. Find the earliest event by time

```weaveql
time >= $NOW - 1d AND counter = FIRST({ORDER BY time}).counter
```

Matches 4.

## 29. Find the last event ingested in the interval

```weaveql
time >= $NOW - 1d AND counter = LAST({}).counter
```

Matches 5.

## 30. Check for one fatal event

```weaveql
time >= $NOW - 1d AND counter = SINGLE({severity = @fatal}).counter
```

Matches 3.

## 31. Inspect the window only when it contains warnings

```weaveql
time >= $NOW - 1d AND EXISTS({severity = @warning})
```

Matches 1, 2, 3, 4, 5.

## 32. Require two or more errors

```weaveql
time >= $NOW - 1d AND COUNT({severity >= @error}) >= 2
```

Matches 1, 2, 3, 4, 5.

## 33. Compare to the worst severity in scope

```weaveql
time >= $NOW - 1d AND severity = MAX({}.severity)
```

Matches 3.

## 34. Identify messages longer than the window average

```weaveql
time >= $NOW - 1d AND LENGTH(message) > AVG(LENGTH({}.message))
```

Matches 1, 3.

## 35. Use a forward reference for the start instant

```weaveql
LET $start = $NOW - $interval;
LET $interval = 30m;
time >= $start
```

Matches 2, 3.

## 36. Restrict analysis to one storage identity

```weaveql
time >= $NOW - 1d AND storage_id = U'01020304-0506-0708-1112-131415161718'
```

Matches 1, 2, 3, 4, 5.

## 37. Find the source-local day of the earliest event

```weaveql
time >= $NOW - 1d AND local_time.date = FIRST({ORDER BY time}).local_time.date
```

Matches 1, 2, 3, 4.

## 38. Find other messages from a host that logged a timeout

```weaveql
time >= $NOW - 1d AND hostname IN {message LIKE '%timeout%' NOCASE}.hostname
AND message NOT LIKE '%timeout%' NOCASE
```

Matches 3.
