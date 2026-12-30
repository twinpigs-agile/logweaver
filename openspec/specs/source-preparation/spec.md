# Source preparation Specification

## Purpose

Maintain path annotations and review bundles for repository developers. These Git-based tools are independent of the product build and runtime.

## Requirements

### Requirement: Selection and annotation

The root preparation command SHALL annotate before packing. The tools process tracked and nonignored untracked .cpp and .hpp files in repository-relative order, excluding symlinks and files outside the tree. Annotation puts the project-relative forward-slash path on the first line, replacing an earlier generated path and preserving the UTF-8 BOM and existing content below it. Multiline filenames are rejected.

#### Scenario: Renamed source

- **WHEN** a selected file still carries its old generated path
- **THEN** the new path replaces it without duplicating the comment

#### Scenario: Other file types

- **WHEN** a C header and generated ignored untracked C++ files are present
- **THEN** neither receives an annotation or an entry in the complete bundle

#### Scenario: Unsafe name

- **WHEN** a selected path contains a line break
- **THEN** preparation fails instead of emitting a multiline marker

### Requirement: Full and pending review bundles

Packing SHALL publish separate UTF-8 files under build. logweaver-sources.txt contains complete selected files between named begin/end markers. logweaver-changes.txt includes the pending Git subset across index and working tree, identifies additions and records deletions by name alone. Renames are represented as deletion and addition. Each file is published by replacement.

#### Scenario: Mixed edits

- **WHEN** one tracked header has staged and unstaged edits, one source is untracked and another is removed
- **THEN** the pending bundle contains the current header once, a marked new file and a deletion marker

#### Scenario: No uncommitted C++ changes

- **WHEN** only a Markdown document changed
- **THEN** the pending bundle is empty and the complete bundle still includes existing sources
