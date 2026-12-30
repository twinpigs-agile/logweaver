#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

bash scripts/prepare_sources.sh
bash scripts/prepare_openspec.sh
