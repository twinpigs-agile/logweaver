#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Pack all C++ sources and the uncommitted subset into separate UTF-8 files."""

import subprocess

from add_source_paths import ROOT, replace_bytes, source_files


def source_changes():
    # Treat renames as deletion of the old path and addition of the new one.
    status = subprocess.check_output(
        ["git", "--no-optional-locks", "status", "--porcelain=v1", "-z",
         "--untracked-files=all", "--no-renames", "--", "*.cpp", "*.hpp"],
        cwd=ROOT,
    )
    changes = {}
    for entry in status.decode("utf-8").split("\0"):
        if not entry:
            continue
        code, name = entry[:2], entry[3:]
        if "\n" in name or "\r" in name:
            raise ValueError(f"Cannot pack a multiline filename: {name!r}")
        changes[name] = code
    return changes


def main():
    changes = source_changes()
    sections = []
    changed = {name: f"===== DELETED FILE: {name} =====\n"
               for name, code in changes.items() if "D" in code}
    for path in source_files():
        name = path.relative_to(ROOT).as_posix()
        source = path.read_text(encoding="utf-8-sig")
        if not source.endswith("\n"):
            source += "\n"
        section = f"===== BEGIN FILE: {name} =====\n{source}===== END FILE: {name} =====\n"
        sections.append(section)
        if name in changes:
            code = changes[name]
            prefix = f"===== NEW FILE: {name} =====\n" if code == "??" or "A" in code else ""
            changed[name] = prefix + section

    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    for output, entries in (
        (build / "logweaver-sources.txt", sections),
        (build / "logweaver-changes.txt", [changed[name] for name in sorted(changed)]),
    ):
        replace_bytes(output, "\n".join(entries).encode("utf-8"))
        print(f"Packed {len(entries)} source files into {output}")


if __name__ == "__main__":
    main()
