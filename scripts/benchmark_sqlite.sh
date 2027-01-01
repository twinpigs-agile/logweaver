#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
cd "${BUILD:-$here/build/iid-release}"
grep -q '^CMAKE_BUILD_TYPE:STRING=Release$' CMakeCache.txt || { echo "Expected a Release build" >&2; exit 1; }
work=$(mktemp -d /tmp/logweaver-perf.XXXXXXXX)
trap 'rm -rf -- "$work"' EXIT
flags=()
if grep -q "struct EventKey" ../../src/daemon/sqlitestatement.hpp; then flags+=(-DW42); fi
g++ "${flags[@]}" -std=c++20 -O3 -DNDEBUG -I../.. -I"${SQLITE_INCLUDE:-../phase3d-sqlite}" "$here/tests/benchmarks/sqlite.cpp" \
 CMakeFiles/logweaver_daemon_tests.dir/src/daemon/{database,sqlitedatabase}.cpp.o \
 -L. -llogweaver_query_sqlite -llogweaver_query -llogweaver_sqlite_schema -llogweaver_core \
 "${SQLITE:--l:libsqlite3.so.0}" -ldl -lpthread -lm -o "$work/bench"
for layout in ${LAYOUTS:-native}; do
 for dataset in ${DATASETS:-10000:blob:50 100000:mixed:500 1000000:small:1000}; do
    IFS=: read -r n mode batch <<< "$dataset"
    "$work/bench" "$work/db-$layout-$dataset" "$layout" "$n" "$mode" "$batch"
 done
done
