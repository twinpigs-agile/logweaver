# LogWeaver repository guidance

- Before changing behavior, read the affected [OpenSpec specifications](openspec/specs/)
  and applicable Accepted decisions in the [ADR index](docs/adr/README.md).
- Follow the [OpenSpec project workflow](openspec/config.yaml) for behavioral
  changes. Keep the change's specification deltas, scenarios and tests aligned.
- During design, record significant choices using the [ADR template](docs/adr/template.md)
  and link them from `design.md`. Use Proposed unless the project author has
  explicitly approved the decision. Routine work that preserves architectural
  decisions needs no ADR.
- Respect Accepted ADRs. Flag conflicts and propose a linked successor with
  rationale for any replacement. Preserve historical decisions.
- Before finishing, check implementation, specs and ADRs for consistency,
  verify the index and cross-links, and report ADRs awaiting acceptance.
- At the end of each repository task, run `bash prepare_texts.sh` from the
  repository root. Verify that it refreshed the full and uncommitted text
  bundles for both sources and OpenSpec in `build/`.
