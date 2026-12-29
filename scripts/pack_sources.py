#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Collect LogWeaver C++ sources into one UTF-8 text file for sharing."""

from add_source_paths import ROOT, replace_bytes, source_files


def main():
    files = list(source_files())
    sections = []
    for path in files:
        name = path.relative_to(ROOT).as_posix()
        source = path.read_text(encoding="utf-8-sig")
        if not source.endswith("\n"):
            source += "\n"
        sections.append(f"===== BEGIN FILE: {name} =====\n{source}===== END FILE: {name} =====\n")

    output = ROOT / "build" / "logweaver-sources.txt"
    output.parent.mkdir(exist_ok=True)
    replace_bytes(output, "\n".join(sections).encode("utf-8"))
    print(f"Packed {len(files)} source files into {output}")


if __name__ == "__main__":
    main()
