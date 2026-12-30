#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."

python_cmd=python3
if command -v python >/dev/null && python -c 'import sys; sys.exit(sys.version_info < (3, 9))'; then
    python_cmd=python
fi

"$python_cmd" -B scripts/add_source_paths.py
"$python_cmd" -B scripts/pack_sources.py
