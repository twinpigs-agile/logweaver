# Original event UTC offsets

[ADR 0019](adr/0019-preservation-of-original-event-utc-offsets.md) adds source clock metadata to the pre-release
formats. Use fresh storage v8 and [SQLite v5](adr/0021-sqlite-event-layout.md) together. There is no conversion.
Keep older stores separately with their matching binaries.

## Four distinct coordinates

| Coordinate | Meaning | Example for a single event |
| --- | --- | --- |
| time | UTC instant from time base plus monotonic nanoseconds | Dec 31 23:30 UTC |
| local_time | Same instant projected with the source's recorded +120 minutes | Jan 1 01:30 |
| time with viewer offset −300 | Same instant in the fixed query calendar | Dec 31 18:30 |
| ingestion_id | Database-local sequence assigned at insertion | 43, even if event 42 occurred later |

The source is the computer's system zone. A process-specific override cannot
give the same shared storage several simultaneous system zones. Windows uses
the system conversion API on UTC instants. On Linux and macOS the provider
uses the system localtime file, tzset and localtime_r. The standalone POSIX
daemon discards an inherited TZ before host startup. Client initialization
never changes the application's TZ. If TZ is set, the client declines to
seed from that override and can still use another process's schedule. Missing
system data, failed conversions, offsets outside ±1439 minutes and non-minute
offsets are unavailable. OS functions can cache rules or silently fall back
to UTC. Detection is limited to errors exposed by the platform.

## Ownership and locking

1. Explicit initialization and lazy initialization on the first valid write
   both enter the same storage constructor. It prepares a candidate before
   taking the storage mutex. This can incur OS calendar work even on open.
   A failed client initialization retains the existing retry behavior.
2. A creator publishes the candidate in the staging file. An opener validates
   the storage and checks current coverage again under the mutex. It installs
   a usable candidate only if the mapped schedule is absent, invalid or
   out of range. A concurrent valid publication wins. Calendar failure alone
   leaves creation and reopening successful.
3. The daemon checks immediately at startup, before connecting to SQLite.
   Its existing application thread checks around collection and maintenance
   and divides long waits at the next poll deadline. It keeps the configured
   collection cadence, including database outage retries. Discovery has no
   storage guard. Only publication takes the usual short storage lock.
4. Once initialized, each ordinary write reads the block under the existing
   storage lock. It checks CRC, count, increasing boundaries and minute
   ranges and matches the checked sum of time_base and monotonic_ns. At most
   three intervals are examined. Overflow or a miss produces unknown. No
   allocation, added lock, clock conversion, daemon request, retry or per-miss
   report occurs. A write after long inactivity follows exactly this path.
   Locally generated SYSTEM events also use the stored intervals.

## Coverage and refresh

A fresh schedule covers the preceding hour (clipped at the Unix epoch)
through 48 hours ahead. Sampling is at most 900 seconds apart. A changed
offset brackets a transition. Integer bisection finds the first changed
second. The change may have either sign and any supported minute magnitude.
The algorithm assumes at most one transition per probe interval and at most
two transitions per complete window. Two changes within one probe can go
unseen. Excess detected transitions or failed discovery yield no schedule.

The daemon checks roughly once a minute. It reuses prior discovery with
at least 25 hours remaining if the current sample and both ends of every
interval still match. Otherwise it rebuilds. A detected provider outage
publishes an empty schedule. Each poll republishes even on reuse, so a torn
block can heal without waiting for a different zone. The restart path
rediscovers the schedule.

| Situation | Behavior |
| --- | --- |
| No daemon yet | Creation or opening may seed coverage. Otherwise record unknown. |
| Daemon stops | Published intervals remain usable to their exclusive end. No extrapolation. |
| Sleep or a clock jump | Lookup uses the event timestamp. A miss stays unknown. The next daemon check can re-anchor the window. |
| Scheduled transition | The last nanosecond before the edge uses the earlier minutes. The exact edge uses the new minutes. |
| Manual system change | Normally visible at the next poll, within about 60 seconds of OS visibility plus work and scheduling delay. Existing events keep their bytes. |
| Same current offset but different future rules | Endpoint checks may not distinguish the new zone. Full rediscovery normally happens after about 23 hours. |

A blocked pass, suspension, unavailable OS data or a stopped daemon has no
hard refresh deadline. System clock changes do not rewrite LogWeaver's
existing time base. Selection always follows the event's recorded instant.
The schedule stores no zone name or historical database.

## Wire and database layout

The leading 228 bytes retain the configuration, global counter and identity
blocks. At byte 228 one 44-byte little-endian block precedes the first
descriptor table. The opposite edge has no schedule. Its layout is four
unsigned 64-bit UTC nanosecond boundaries, three signed 16-bit offsets, a
16-bit unsigned active count and CRC-32 over the first 40 bytes. Count zero
means absent. Intervals share endpoints and are half open. Publication
updates only this block. Configuration, record validation, counter recovery,
descriptors and clock generations are independent. The complete required
size is 500 + 40 times the ring count + sum of ring sizes. A ring needs at
least 223 bytes including two 60-byte states.

The v8 record appends a signed little-endian int16 at byte 101, making the
header 103 bytes. The existing payload CRC starts at byte 44. Distances
and counters remain 64-bit. The sentinel −32768 maps to SQL NULL and
known UTC maps to zero. All other out-of-range values fail structural
decoding. The nullable INTEGER utc_offset_minutes is checked in the STRICT
events table. No new index or second timestamp is stored. Snapshots,
iteration, collection and insertion preserve the original metadata.
The collector never samples its own offset for an incoming record.

The installed C and C++ logging interfaces have no public event reader.
The internal Record accessor returns the wire code. RetrievedEvent carries
optional signed minutes for each available get_events position. No public API
or ABI change is needed. See the [language reference](weaveql-language.md)
and [verification report](weaveql-language-verification.md).
