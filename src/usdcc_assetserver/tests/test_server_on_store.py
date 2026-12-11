"""The server on a real store, which posts its events to it itself. Skipped without one
(real_store.py), and without the token the store's webhook sends:

    USDCC_ASSETSERVER_TEST_EVENTS_TOKEN   what the store was given as its webhook's token

The server is the command's `serve`, on the port the store's webhook posts to.
"""

from __future__ import annotations

import argparse
import asyncio
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import httpx

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))

from real_store import EVENTS_PORT, STORE_URL, RealStore, needs_store, store_keys

from usdcc_assetserver import __main__ as command
from usdcc_assetserver.auth import Users

EVENTS_TOKEN = os.environ.get("USDCC_ASSETSERVER_TEST_EVENTS_TOKEN", "")


@needs_store
@unittest.skipUnless(EVENTS_TOKEN and EVENTS_PORT, "no webhook of the store's, or no token of it, is named")
class ServerOnAStore(RealStore):
    async def asyncSetUp(self) -> None:
        # The library is made while the tests' receiver listens, as for every test of a store.
        await super().asyncSetUp()
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.state = Path(folder.name) / "state"
        token_file = Path(folder.name) / "events-token"
        token_file.write_text(EVENTS_TOKEN, encoding="utf-8")
        keys = store_keys()
        environment = mock.patch.dict(
            os.environ, {command.ACCESS_KEY_VARIABLE: keys.access_key, command.SECRET_KEY_VARIABLE: keys.secret_key}
        )
        environment.start()
        self.addCleanup(environment.stop)
        where = ["--store", STORE_URL, "--region", keys.region, "--library", self.bucket, "--state", str(self.state)]
        how = ["--port", str(EVENTS_PORT), "--events-token-file", str(token_file), "--log-level", "error"]
        self.arguments: argparse.Namespace = command.parser().parse_args(["serve", *where, *how])
        self.serving: asyncio.Task[str] | None = None
        self.made: list = []
        token = Users(self.state / command.USERS_FILE).add("anna", self.bucket, ["read"])
        self.api = httpx.AsyncClient(
            base_url=f"http://127.0.0.1:{EVENTS_PORT}/api/v1/libraries/{self.bucket}",
            headers={"Authorization": f"Bearer {token}"},
            timeout=30.0,
        )
        # From here the store's webhook reaches the server and not the tests' receiver.
        await self.stop_listening()
        await self.start_server()

    async def asyncTearDown(self) -> None:
        await self.stop_server()
        await self.api.aclose()
        await super().asyncTearDown()

    async def start_server(self) -> None:
        self.made = []
        self.serving = asyncio.create_task(command.serve(self.arguments, None, self.made.append))
        for _ in range(400):
            if self.serving.done():
                self.serving.result()
            if self.made and self.made[0].started:
                return
            await asyncio.sleep(0.05)
        self.fail("The server didn't start")

    async def stop_server(self) -> None:
        if self.serving is not None:
            self.made[0].should_exit = True
            await asyncio.wait_for(self.serving, 30)
            self.serving = None

    async def names(self, folder: str, wanted: list[str], seconds: float = 15) -> list[str]:
        """The folder's names, once they're `wanted` or the time is up."""
        names: list[str] = []
        for _ in range(int(seconds * 10)):
            answered = await self.api.get(f"/tree/{folder}")
            if answered.status_code == 200:
                names = [entry["name"] for entry in answered.json()["entries"]]
            if names == wanted:
                break
            await asyncio.sleep(0.1)
        return names

    async def test_a_file_put_into_the_store_is_listed_and_read(self) -> None:
        data = b"#usda 1.0\n(put there by an S3 tool)\n"
        await self.store.put_small(self.bucket, "Props/My Crate/Crate.usd", data)
        # No scan and no waiting for a night: the store told the server.
        self.assertEqual(await self.names("Props/My Crate", ["Crate.usd"]), ["Crate.usd"])
        (entry,) = (await self.api.get("/tree/Props/My Crate")).json()["entries"]
        self.assertEqual(entry["size"], len(data))

        answered = await self.api.get("/files/Props/My Crate/Crate.usd")
        self.assertEqual(answered.status_code, 307, answered.text)
        # The store is asked with no login: only the URL.
        self.assertEqual((await self.plain.get(answered.headers["location"])).content, data)

        await self.store.delete(self.bucket, "Props/My Crate/Crate.usd")
        self.assertEqual(await self.names("", []), [])

    async def test_nothing_is_missed_while_the_server_is_stopped(self) -> None:
        await self.store.put_small(self.bucket, "Props/before.usd", b"before")
        self.assertEqual(await self.names("Props", ["before.usd"]), ["before.usd"])
        await self.stop_server()
        for name in ("a.usd", "b.usd", "c.usd"):
            await self.store.put_small(self.bucket, f"Props/{name}", name.encode())
        await self.store.delete(self.bucket, "Props/before.usd")
        # Started again on its index, it doesn't scan: the store sends what it kept meanwhile.
        await self.start_server()
        wanted = ["a.usd", "b.usd", "c.usd"]
        self.assertEqual(await self.names("Props", wanted, seconds=60), wanted)


if __name__ == "__main__":
    unittest.main()
