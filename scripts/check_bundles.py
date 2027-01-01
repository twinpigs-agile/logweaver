#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Read-only check of the four review bundles against the current checkout."""

from add_source_paths import ROOT, project_files
from pack_openspec import OPENSPEC_PATHS, document_section
from pack_sources import SOURCE_PATHS, file_changes, text_section


def check(paths, render, full, pending, required):
    files = {p.relative_to(ROOT).as_posix(): p for p in project_files(paths)}
    missing = required.difference(files)
    if missing:
        raise SystemExit(f"Missing review inputs: {sorted(missing)}")

    changes = {name: code for name, code in file_changes(paths).items() if name in files or "D" in code}
    for name, entries in ((full, files), (pending, changes)):
        output = ROOT / "build" / f"logweaver-{name}.txt"
        with output.open("rb") as stream:
            for i, path in enumerate(sorted(entries)):
                code = changes.get(path, "") if name == pending else ""
                expected = "\n" if i else ""
                if path in files:
                    if code == "??" or "A" in code:
                        expected += f"===== NEW FILE: {path} =====\n"
                    expected += render(files[path], path)
                else:
                    expected += f"===== DELETED FILE: {path} =====\n"
                data = expected.encode("utf-8")
                if stream.read(len(data)) != data:
                    raise SystemExit(f"{output.name}: stale or missing section at {path}")
            if stream.read(1):
                raise SystemExit(f"{output.name}: unexpected trailing data")
        print(f"Verified {output.name}")


if __name__ == "__main__":
    check(SOURCE_PATHS, text_section, "sources", "changes", {
        "include/logweaver/logger.h", "include/logweaver/logger.hpp", "tests/client/c_client.c",
        "tests/rpc/reader.capnp", "src/query/semantic.cpp", "tests/query/test_semantic.cpp", "CMakeLists.txt", "prepare_texts.sh",
    })
    check(OPENSPEC_PATHS, document_section, "openspec", "openspec-changes", {
        "docs/adr/README.md", "docs/viewer-design.md", "openspec/config.yaml",
    })
