#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Maintain the project-relative path on the first line of each C++ file."""

import codecs
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parent.parent
PREFIX = b"// File: "
EXCLUSIONS = tuple(
    f":(exclude,glob,icase)**/{directory}/**"
    for directory in ("build", "cmake-build-*", "CMakeFiles", "_deps", "third_party", "third-party",
                      "thirdparty", "vendor", "external", "generated", "deps", "node_modules", ".venv",
                      ".idea", ".vs", ".vscode", "__pycache__", "tmp", "temp")
)


def source_paths(extensions):
    """Only project source roots and top-level translation units."""
    return tuple(f":(glob){prefix}*.{ext}"
                 for prefix in ("", "include/**/", "src/**/", "tests/**/", "examples/**/")
                 for ext in extensions)


# Only these files use the generated // File: line. C headers use block comments.
ANNOTATION_PATHS = source_paths(("cpp", "hpp")) + EXCLUSIONS


def project_files(pathspecs):
    """Include untracked files while respecting the project's Git exclusions."""
    names = subprocess.check_output(
        ["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard",
         "--", *pathspecs],
        cwd=ROOT,
    )
    for name in sorted(set(names.decode("utf-8").split("\0"))):
        path = ROOT / name
        if not path.is_file() or path.is_symlink() or not path.resolve().is_relative_to(ROOT):
            continue
        if "\n" in name or "\r" in name:
            raise ValueError(f"Cannot use a multiline filename: {name!r}")
        yield path


def replace_bytes(path, data):
    """Publish a complete file in one step, preserving existing permissions."""
    output = tempfile.NamedTemporaryFile(dir=path.parent, delete=False)
    temporary = Path(output.name)
    try:
        with output:
            output.write(data)
        if path.exists():
            shutil.copymode(path, temporary)
        os.replace(temporary, path)
    finally:
        temporary.unlink(missing_ok=True)


def add_path(path):
    original = path.read_bytes()
    bom = codecs.BOM_UTF8 if original.startswith(codecs.BOM_UTF8) else b""
    body = original[len(bom):]
    first, _, rest = body.partition(b"\n")
    newline = b"\r\n" if first.endswith(b"\r") else b"\n"
    comment = PREFIX + path.relative_to(ROOT).as_posix().encode("utf-8")

    # Replace our previous path after a rename, preserving other comments.
    if first.startswith(PREFIX) and first.rstrip(b"\r").endswith((b".cpp", b".hpp")):
        body = rest

    updated = bom + comment + newline + body
    if updated == original:
        return False
    replace_bytes(path, updated)
    return True


if __name__ == "__main__":
    files = list(project_files(ANNOTATION_PATHS))
    changed = sum(add_path(path) for path in files)
    print(f"Updated {changed} of {len(files)} source files.")
