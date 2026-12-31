# Source preparation Specification

## Purpose

Maintain path annotations and review bundles for repository developers. These Git-based tools are independent of the product build and runtime.

## Requirements

### Requirement: Selection and annotation

The root command SHALL annotate project .cpp and .hpp files before packing. Annotation replaces the generated first-line path, preserving UTF-8 BOM and following content. Review selection SHALL also include project C and C++ sources, headers, inline files, tests, build inputs, example configs and maintenance scripts without annotating additional types. Exclude generated output, third-party code, local settings, symlinks and outside paths. Reject multiline names.

#### Scenario: Renamed source

- **WHEN** a selected C++ file still carries its old generated path
- **THEN** the new path replaces it without duplicating the comment

#### Scenario: Other file types

- **WHEN** the public C and C++ headers, a C client test, project scripts and ignored generated files are present
- **THEN** the headers, test and scripts appear once, only the C++ header receives a path annotation and generated files stay out

#### Scenario: Review coverage

- **WHEN** project sources use .c, .h, .cc, .cpp, .cxx, .hh, .hpp, .hxx, .inl, .ipp or .tpp
- **THEN** both source inventories apply the same selection including the public interfaces, C client fixture and query tests

#### Scenario: Unsafe name

- **WHEN** a selected path contains a line break
- **THEN** preparation fails instead of emitting a multiline marker

### Requirement: Full and pending review bundles

Publish four UTF-8 files by replacement under build. Each pair SHALL share selection across tracked and nonignored untracked files, in unique sorted relative path order with forward slashes. Full files use named begin/end markers around current text with BOM removed, LF newlines and a final newline. Pending files include staged and unstaged changes, flag additions and mark deletions by name alone. Renames are deletion plus addition.

#### Scenario: Mixed edits

- **WHEN** one header has staged and unstaged edits, a file with spaces is untracked and another file is removed
- **THEN** logweaver-changes.txt contains the current header once, a marked new file and a deletion marker while logweaver-sources.txt includes only current files

#### Scenario: No uncommitted C++ changes

- **WHEN** only a design document under docs changes
- **THEN** it appears in logweaver-openspec.txt and logweaver-openspec-changes.txt alongside applicable ADR and OpenSpec entries and the pending source bundle is empty
