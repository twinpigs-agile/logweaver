# Design

## Context

The [proposal](proposal.md) addresses a difference between application DDL and the catalog at the end of a token stream.

## Goals / Non-Goals

Preserve the version 1 contract under [ADR 0006](../../../../docs/adr/0006-database-local-ingestion-batch-identifiers.md). Leave tokenization and storage operations unchanged.

## Decisions

When just one stream ends, permit a single unmatched semicolon after a matched non-semicolon token. Ask the tokenizer to confirm the remaining input contains only whitespace or comments. Keep one bit of state and consume each input once, without allocation.

## Risks / Trade-offs

Ignoring every final unmatched semicolon could equate one terminator with two. Remembering the previous token prevents that. Ordinary comparisons still check the trigger body and quoted text.
