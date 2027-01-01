#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
import argparse
import random
from pathlib import Path
import subprocess
import tempfile


def run(server, client, rows, block, mode):
    examples = Path(__file__).resolve().parents[1] / "docs" / "weaveql-examples.md"
    with tempfile.TemporaryDirectory(prefix="lw-rpc-") as root:
        with subprocess.Popen([server, root, str(rows), str(block), mode],
                              stdout=subprocess.PIPE, text=True) as process:
            try:
                port = int(process.stdout.readline())
                if not 0 < port < 65536:
                    raise RuntimeError("Invalid local endpoint")
                subprocess.run([client, str(port), root, str(rows), str(block), mode, str(examples)],
                               check=True, timeout=180)
                out, _ = process.communicate(timeout=30)
                print(out, flush=True)
                if process.returncode:
                    raise RuntimeError("RPC server failed")
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("server")
    parser.add_argument("client")
    parser.add_argument("--measure", action="store_true")
    parser.add_argument("--series", action="store_true")
    args = parser.parse_args()
    if args.series:
        cases = [(n, size, "series-" + distribution) for n in (10000, 100000, 1000000)
                 for size in (256, 1000, 4096, 8192, 16384, 65536) for distribution in ("short", "mixed")]
        cases.append((100000, 4096, "series-mixed-2"))
        random.Random(2027).shuffle(cases)
        for n, size, mode in cases:
            run(args.server, args.client, n, size, mode)
    elif args.measure:
        for n in (10000, 100000, 1000000):
            for size in (256, 1000, 4096, 8192, 16384, 65536):
                run(args.server, args.client, n, size, "measure")
    else:
        run(args.server, args.client, 40, 3, "test")
