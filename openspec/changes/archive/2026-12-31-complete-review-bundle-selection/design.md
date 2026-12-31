# Design

## Context

The public C constants define the codes used by C++ under [ADR 0009](../../../../docs/adr/0009-ascending-severity-codes.md). Reviewers need both headers. The existing path annotator only understands C++ line comments.

## Goals / Non-Goals

Expand review coverage without changing source annotation syntax or the output format. This maintenance change needs no new ADR.

## Decisions

Separate the narrow annotation pathspecs from the review inventory. Use Git pathspecs for project roots, extensions and specific build inputs. Use the same filters for status and file enumeration. Preserve NUL-delimited Git paths, sorted unique names and UTF-8 normalization. Keep design documents in the documentation bundle. Check generated content against the working tree and exercise Git states in a disposable repository.

## Risks / Trade-offs

Allowlisting avoids local configuration and arbitrary text files. A new build input or source root needs a selection review. Keep Bash launchers compatible with Git Bash and Linux.
