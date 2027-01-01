#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Exercise the actual foreground daemon and public logger in a fresh home.
from contextlib import closing
import os
from pathlib import Path
import re
import sqlite3
import subprocess
import sys
import tempfile
import time


def wait_until(check, process):
    end = time.monotonic() + 30
    while time.monotonic() < end:
        result = check()
        if result:
            return result
        if process.poll() is not None:
            raise RuntimeError(f"{process.args} exited with {process.returncode}")
        time.sleep(.01)
    raise TimeoutError(str(process.args))


def run(home, daemon, app, viewer, mode, samples):
    env = dict(os.environ, LOGWEAVER_HOME=str(home))
    db = home / "database" / "logweaver.db"
    config = "[collector]\ninterval_ms=20\n[database]\nretention_days=1\n"
    if mode == 0:
        # A temporary non-directory forces the real retry path before the first listener.
        db = home / "recovered" / "logweaver.db"
        db.parent.write_bytes(b"fixture")
        config += "directory=recovered\n"
    if mode >= 0:
        config += "[rpc]\nenabled=1\n"
    (home / "logweaverd.conf").write_text(config, encoding="utf8")
    log, client = home / "daemon.log", home / "viewer.log"
    processes = []
    try:
        with log.open("w") as output:
            host = subprocess.Popen([daemon, "--foreground"], env=env, stderr=output)
        processes.append(host)

        def ready():
            if not db.is_file():
                return False
            with closing(sqlite3.connect(db)) as sql:
                try:
                    if sql.execute("SELECT count(*) FROM events WHERE tag='seed'").fetchone()[0] < 4200:
                        return False
                    # Mode 0 committed to a different database. The normal collector must
                    # replay those ring records before mode 1 fixes its history boundary.
                    if mode == 1:
                        return sql.execute("SELECT count(*) FROM events WHERE tag='n2'").fetchone()[0] == samples
                    return True
                except sqlite3.OperationalError:
                    return False

        if mode == 0:
            wait_until(lambda: "database unavailable" in log.read_text(), host)
            assert "query RPC listening" not in log.read_text()
            db.parent.unlink()
        wait_until(ready, host)
        if mode < 0:
            assert "query RPC listening" not in log.read_text()
        else:
            endpoint = wait_until(lambda: re.search(r"listening on 127\.0\.0\.1:(\d+)", log.read_text()), host)
            writers = 2 if mode == 2 else 1
            with client.open("w") as output:
                view = subprocess.Popen([viewer, endpoint[1], str(samples * writers), str(mode)],
                                        env=env, stdout=output)
            processes.append(view)
            wait_until(lambda: "ready" in client.read_text(), view)
            children = []
            for i in range(writers):
                child = subprocess.Popen([app, f"m{mode}p{i}", str(samples), "31"], stdout=subprocess.PIPE,
                                         text=True, env=env)
                processes.append(child)
                children.append(child)
            calls = {}
            for child in children:
                lines, _ = child.communicate(timeout=20)
                assert child.returncode == 0
                for line in lines.splitlines():
                    key, start, end = line.split()
                    calls[key] = (int(start), int(end))
            wait_until(lambda: "complete" in client.read_text(), view)
            with closing(sqlite3.connect(db)) as sql:
                for line in client.read_text().splitlines():
                    if not line.startswith("event "):
                        continue
                    _, key, *fields = line.split()
                    notice, begin, selected, decoded, event_id, counter, crc, utc, offset, high, low, reception = map(int, fields)
                    start, end = calls.pop(key)
                    actual = sql.execute("SELECT message,counter,record_crc,utc_ns,coalesce(utc_offset_minutes,9999),"
                                         "storage_id FROM events WHERE ingestion_id=?", (event_id,)).fetchone()
                    assert actual == (key, counter, crc, utc, offset, high.to_bytes(8, "big") + low.to_bytes(8, "big"))
                    assert start <= end and start <= decoded and 0 < utc
                    print("latency_ns", mode, end-start, notice-start if notice else -1,
                          selected-begin, decoded-selected, decoded-start, reception)
                assert not calls
                assert sql.execute("PRAGMA integrity_check").fetchone()[0] == "ok"
                assert sql.execute("SELECT count(*) FROM events WHERE utc_ns=0").fetchone()[0] == 0
        subprocess.run([daemon, "--stop"], env=env, timeout=10, check=True, stdout=subprocess.DEVNULL)
        assert host.wait(timeout=15) == 0
        if mode >= 0:
            assert view.wait(timeout=10) == 0
    except BaseException:
        print(log.read_text(), file=sys.stderr)
        if client.exists():
            print(client.read_text()[-500:], file=sys.stderr)
        raise
    finally:
        for p in reversed(processes):
            if p.poll() is None:
                p.kill()
                p.wait()


def main(daemon, app, viewer, samples="8"):
    with tempfile.TemporaryDirectory(prefix="lw-daemon-rpc-") as root:
        home = Path(root)
        (home / "logweaver.conf").write_text(
            "[buffers]\n0=8M\n[routing]\n" +
            "".join(f"{k}=0\n" for k in "trace debug info warning error critical fatal system".split()))
        subprocess.run([app, "seed", "4210", "0"], env=dict(os.environ, LOGWEAVER_HOME=root),
                       check=True, timeout=35)
        run(home, daemon, app, viewer, -1, 0)
        for mode in range(3):
            # Age a real seed row while the database is closed. Let normal maintenance remove it.
            with closing(sqlite3.connect(home / "database" / "logweaver.db")) as sql:
                sql.execute("UPDATE events SET utc_ns=0,time_base=0,monotonic_ns=0 "
                            "WHERE ingestion_id=(SELECT min(ingestion_id) FROM events WHERE tag='seed')")
                sql.commit()
            run(home, daemon, app, viewer, mode, int(samples))


if __name__ == "__main__":
    main(*sys.argv[1:])
