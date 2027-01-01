#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Optional pycapnp probe using the local fixture.
import asyncio
from pathlib import Path
import subprocess
import sys
import tempfile

import capnp


async def exercise(schema, port):
    class Receiver(schema.QueryReceiver.Server):
        def __init__(self, fail):
            self.calls, self.ids = [], []
            self.entered = asyncio.Event()
            self.resume = asyncio.Event()
            self.fail = fail

        async def push(self, block, **kwargs):
            self.calls.append("push")
            if len(self.calls) == 1:
                self.entered.set()
                await self.resume.wait()
                if self.fail:
                    raise ValueError("rejected")
            self.ids.extend(block.ids)

        async def drain(self, **kwargs):
            self.calls.append("drain")

        async def finish(self, block, status, **kwargs):
            self.calls.append("finish")
            self.ids.extend(block.ids)

    class Observer(schema.DatabaseObserver.Server):
        async def changed(self, state, **kwargs):
            initial.set_result(state.lastIngestionId)

    stream = await capnp.AsyncIoStream.create_connection(host="127.0.0.1", port=port)
    client = capnp.TwoPartyClient(stream)
    reader = client.bootstrap().cast_as(schema.LogReader)
    state = (await reader.getState()).state
    assert state.lastIngestionId == 40 and (state.databaseId.high or state.databaseId.low)
    assert schema.Value.new_message(integer=-(2**63)).integer == -(2**63)
    assert schema.Uuid.new_message(high=2**64-1).high == 2**64-1
    assert schema.Value.new_message().which() == "null"
    program = {"program": "time >= @1970-01-01T00:00Z"}
    assert (await reader.validate(request=program)).result.which() == "ok"
    initial = asyncio.get_running_loop().create_future()
    sub = (await reader.observe(observer=Observer())).subscription
    assert await initial == 40
    await sub.unsubscribe()
    slots = (await reader.getEvents(ids=[2, 3, 2])).result.events
    assert slots[0].event.message == b"a\0b" and slots[1].which() == "missing"
    assert slots[2].event.offset.which() == "unknown"
    assert (await reader.readAttachment(request={"ingestionId": 2, "length": 3})).result.chunk.bytes == b"\1\0\2"
    print("state, validation, observer, events, range and scalar checks passed", flush=True)

    async def query(sink):
        return await reader.query(request={"input": program, "limit": 32, "initial": 0}, receiver=sink)

    for case in ("delay", "failure", "cancel"):
        sink = Receiver(case == "failure")
        task = asyncio.create_task(query(sink))
        await sink.entered.wait()
        await reader.getState()
        print(case, "before release", sink.calls, "done", task.done(), flush=True)
        assert sink.calls == ["push"] and not task.done()
        if case == "cancel":
            task.cancel()
        sink.resume.set()
        try:
            result = await task
        except asyncio.CancelledError:
            assert case == "cancel"
        except capnp.KjException as exc:
            if case != "failure":
                raise
            print("rejected", str(exc)[:120])
        else:
            assert case == "delay" and result.result.which() == "ok"
            assert sink.ids == [1, 2] + list(range(4, 34))
            assert sink.calls == ["push"] * 8 + ["drain", "push", "push", "finish"]
        print(case, "after release", sink.calls, flush=True)
        await reader.getState()
    client.close()
    stream.close()



async def main(server, include):
    schema = capnp.load(str(Path(__file__).resolve().parents[1] / "src/rpc/reader.capnp"),
                        imports=[str(Path(include).resolve())])
    with tempfile.TemporaryDirectory(prefix="lw-python-") as root:
        with subprocess.Popen([server, root, "40", "3", "python"], stdout=subprocess.PIPE, text=True) as process:
            try:
                port = int(process.stdout.readline())
                assert 0 < port < 65536
                async with capnp.kj_loop():
                    await asyncio.wait_for(exercise(schema, port), timeout=20)
                print((await asyncio.to_thread(process.communicate, timeout=15))[0])
                assert process.returncode == 0
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()


if __name__ == "__main__":
    asyncio.run(main(*sys.argv[1:]))
