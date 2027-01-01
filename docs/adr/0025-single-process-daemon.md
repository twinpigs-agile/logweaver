# ADR 0025 — Single-process daemon with isolated ingestion and query execution responsibilities

- **Date** 2027-01-01
- **Status** Accepted

## Context

The architect requires one service lifecycle, installation, configuration
and administration boundary. A viewer can pause indefinitely. Collection
must continue when query capacity runs out.

## Decision

One operating system process owns storage discovery and management,
shared-memory snapshots, ingestion, SQLite persistence, retention,
publication of committed state, internal diagnostics, native query RPC,
client connections and query workers. The writer publishes directly to
an in-process latest-state slot. It never waits for query capacity,
worker completion, RPC delivery or client progress. Bound query resources
and give each reader its own connection. Keep the writer independent.

Logging applications, viewers, Python consumers and independent tests
may run separately. N2's server executable represents a subsystem in
tests only. The actual daemon embeds the optional service. Only an explicit build
and runtime opt-in may start the experimental IPv4 loopback listener.

## Alternatives considered

A separate broker or query service could isolate crashes, but adds
installation, lifecycle coordination, configuration and mandatory IPC
for state notifications. Executing queries on the collector would couple
snapshot acquisition to reader latency.

## Consequences

Direct publication reduces operational complexity. Threads share one
address space, failure domain, CPU, memory, scheduler and storage bandwidth.
SQLite contention remains possible. There is no process-level fault
isolation. Handle exceptions at job and connection boundaries, stop
admission before cancelling deliveries and join workers during shutdown.
Measure ingestion progress with saturated readers and suspended callbacks.

## Related decisions and specifications

- [RPC](0023-local-capnp-rpc.md) and [caller-owned pages](0024-client-owned-rpc-pages.md)
- [Hosting](../../openspec/specs/daemon-hosting/spec.md) and [local RPC](../../openspec/specs/local-query-rpc/spec.md)
