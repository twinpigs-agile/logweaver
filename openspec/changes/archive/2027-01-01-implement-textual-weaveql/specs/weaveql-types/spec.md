## MODIFIED Requirements

### Requirement: Default event schema

Queries SHALL return non-null fields unless marked.

|Position|Fields|Type|
|---|---|---|
|1|storage_id|UUID|
|2–4|counter, record_crc, ring|integer|
|5–6|received_ns, time_base|timestamp|
|7|monotonic_ns|duration|
|8|time|timestamp (utc_ns)|
|9–10|hostname, process|text|
|11–12|pid, tid|integer|
|13|severity|severity|
|14–16|tag, message, format|text|
|17|blob|binary|
|18|utc_offset|nullable integer|
|19|local_time|nullable derived timestamp|

#### Scenario: Temporal origin

- **WHEN** a boot-relative monotonic duration is added to the Unix timestamp time_base
- **THEN** the result is a timestamp and both types store signed 64-bit nanoseconds

#### Scenario: Event selection

- **WHEN** a predicate selects an event
- **THEN** all 19 fields appear in this order

#### Scenario: Unknown event column

- **WHEN** a field reference names ingestion_id, utc_ns or an unknown name
- **THEN** analysis reports unknown_field
