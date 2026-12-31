#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Pack OpenSpec artifacts, reports and Codex integration without editing them."""

from add_source_paths import EXCLUSIONS
from pack_sources import pack_files, text_section


OPENSPEC_PATHS = (
    "openspec/",  # Specs, configuration, active changes and archives.
    "docs/", "README.md", "AGENTS.md", "src/storage/README.md",
    "reports/",
    ":(glob,icase)*openspec*.md",
    ".agents/skills/.openspec-target",
    ".agents/skills/openspec/",
    ":(glob).agents/skills/openspec-*/**",
    ":(exclude,glob)**/.gitkeep",
    *(f":(exclude,glob,icase)**/*.{ext}" for ext in
      ("db", "db-*", "sqlite", "sqlite3", "tmp", "bak", "exe", "dll", "obj", "o", "pyc")),
) + EXCLUSIONS


def document_section(path, name):
    # Keep references to diagrams and other non-text attachments in the bundle.
    try:
        section = text_section(path, name)
        if "\0" not in section:
            return section
    except UnicodeDecodeError:
        pass
    return f"===== BINARY OR NON-UTF-8 FILE: {name} =====\n"


if __name__ == "__main__":
    pack_files(OPENSPEC_PATHS, "logweaver-openspec.txt", "logweaver-openspec-changes.txt",
               "OpenSpec", document_section)
