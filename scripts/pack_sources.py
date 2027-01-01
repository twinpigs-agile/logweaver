#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Pack project sources and build inputs into full and pending UTF-8 bundles."""

import subprocess

from add_source_paths import EXCLUSIONS, ROOT, project_files, replace_bytes, source_paths


SOURCE_PATHS = source_paths(("c", "h", "cc", "cpp", "cxx", "hh", "hpp", "hxx", "inl", "ipp", "tpp", "capnp")) + (
    "CMakeLists.txt", ":(glob)cmake/**/*.cmake", ":(glob)cmake/**/*.in",
    "conanfile.txt", "profiles/mingw15", "src/platform/client.map",
    "examples/logweaver.conf", "examples/logweaverd.conf",
    ".gitattributes", ".gitignore", "prepare_texts.sh",
    ":(glob)scripts/**/*.sh", ":(glob)scripts/**/*.py",
) + EXCLUSIONS


def file_changes(pathspecs):
    # Treat renames as deletion of the old path and addition of the new one.
    status = subprocess.check_output(
        ["git", "--no-optional-locks", "status", "--porcelain=v1", "-z",
         "--untracked-files=all", "--no-renames", "--", *pathspecs],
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


def text_section(path, name):
    source = path.read_text(encoding="utf-8-sig")
    if not source.endswith("\n"):
        source += "\n"
    return f"===== BEGIN FILE: {name} =====\n{source}===== END FILE: {name} =====\n"


def pack_files(pathspecs, full_name, changes_name, label, section_for=text_section):
    changes = file_changes(pathspecs)
    sections = []
    changed = {name: f"===== DELETED FILE: {name} =====\n"
               for name, code in changes.items() if "D" in code}
    for path in project_files(pathspecs):
        name = path.relative_to(ROOT).as_posix()
        section = section_for(path, name)
        sections.append(section)
        if name in changes:
            code = changes[name]
            prefix = f"===== NEW FILE: {name} =====\n" if code == "??" or "A" in code else ""
            changed[name] = prefix + section

    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    for output, entries in (
        (build / full_name, sections),
        (build / changes_name, [changed[name] for name in sorted(changed)]),
    ):
        replace_bytes(output, "\n".join(entries).encode("utf-8"))
        print(f"Packed {len(entries)} {label} files into {output}")


if __name__ == "__main__":
    pack_files(SOURCE_PATHS, "logweaver-sources.txt", "logweaver-changes.txt", "source")
