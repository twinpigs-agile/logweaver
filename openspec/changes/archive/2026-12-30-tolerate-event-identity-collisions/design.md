# Design

## Context

See [proposal](proposal.md). No prior Accepted decision covers this failure.
[ADR 0001](../../../../docs/adr/0001-tolerate-event-identity-collisions.md)
records the author's choice to preserve committed history and availability.
The following mechanisms implement that policy.

## Goals / Non-Goals

Distinguish an incoming conflict from corrupt evidence without new persistent
state. Leave storage v6, CRCs, client costs, synchronization, retention and
transaction boundaries intact. No historical identity ledger or file restore
workflow.

## Decisions

- Compare durable evidence first. Index exact checkpoint CRCs by counter for
  this UUID. Reject disagreement between checkpoints or with surviving rows.
  Keep startup evidence in memory through an uninterrupted first pass so a
  larger ring can still use a smaller ring's former tip. A higher unrelated checkpoint
  gives no evidence for a gap.
- Scan each validated live copy on every connection. A matching tail or a
  previously restored counter cannot certify earlier records. For K rings and
  L live records, expect O(live bytes + (K + L) log(K + 1)) local work, K
  checkpoint reads and at most K + L indexed event probes plus the floor query.
  Skip records above the floor. No database call under the storage lock.
- Use one transaction per nonempty snapshot. Read current checkpoint evidence
  once per snapshot, joining the prior checkpoint and any overlapping tips
  against their rows by primary key. This protects a contradictory checkpoint
  from being overwritten by a clean suffix. Insert new keys directly and
  probe only conflicts, exact checkpoint keys or retries in the event loop.
  Preserve the committed prefix even with gaps.
  Use the authoritative tail CRC when advancing. Exceptions roll back real
  failures. A typed, constant-size outcome becomes visible only after commit.
  A per-row exception or preflight lookup would increase cost or abort valid work.
- Advance the cursor after store returns. Report a count and representative
  conflict per ring and phase, suppressing matching immediate reports. Use
  non-evicting storage reporting with fallback outside the transaction.
  Keep stop and reconnect behavior for genuine consistency and backend errors.
- Keep the existing single-threaded collector, borrowed validated snapshot,
  one reusable copy buffer and short acquisition lock. Extra state scales with
  ring count. No additional work for writers.

## Risks / Trade-offs

- More startup probes → reserve full history checks for connection time.
- Absent CRC below a checkpoint → suppress retries without inferring a collision.
  Evidence lost to retention and checkpoint movement cannot be reconstructed.
- Repeated startup reports → bound summaries per ring, allow fresh evidence
  on reconnect and never generate diagnostics recursively.
- Lost commit acknowledgement → reload the durable checkpoint on reconnect.
- Interrupted first pass after expiration → suppose A's checkpoint at 1
  is the only durable CRC and reconciliation detects different contents at
  1 in B. A commits 2 before B's transaction fails. Rebuilding the collector
  loses the saved CRC. If B has yet to commit 1 and no other evidence survives,
  its 1 can now be accepted as new. The floor still protects future allocation.
  This accepted limit preserves surviving history and independent transactions
  without an identity ledger, schema change or extra work for writers.

## Migration Plan

Replace the daemon without migrating SQLite or mapped files. Reverting to an
older daemon restores its fatal collision policy.
