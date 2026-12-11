"""The server on a real store, which posts its events to it itself. Skipped without one
(real_store.py), and without the token the store's webhook sends:

    USDCC_ASSETSERVER_TEST_EVENTS_TOKEN   what the store was given as its webhook's token

The server is the command's `serve`, on the port the store's webhook posts to.
"""

from __future__ import annotations

import argparse
import asyncio
import hashlib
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
        token = Users(self.state / command.USERS_FILE).add("anna", self.bucket, ["read", "write"])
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

    async def upload(self, path: str, data: bytes, base: str) -> dict:
        asked = {"path": path, "size": len(data), "sha256": hashlib.sha256(data).hexdigest(), "base": base}
        answered = await self.api.post("/uploads", json={"files": [asked]})
        self.assertEqual(answered.status_code, 200, answered.text)
        return answered.json()["files"][0]

    async def test_a_file_saved_through_the_server_and_a_second_writer_refused(self) -> None:
        path, one, two = "Props/My Crate/Crate.usd", b"#usda 1.0\n(saved)\n", b"#usda 1.0\n(saved again)\n"
        first = await self.upload(path, one, "none")
        # To the store with what the server answered and no login: only the URL and its headers.
        saved = await self.plain.put(first["url"], headers=first["headers"], content=one)
        self.assertEqual(saved.status_code, 200, saved.text)
        opened_at = saved.headers["etag"]
        self.assertEqual(await self.names("Props/My Crate", ["Crate.usd"]), ["Crate.usd"])

        mine, theirs = await self.upload(path, two, opened_at), await self.upload(path, b"theirs", opened_at)
        self.assertEqual((await self.plain.put(mine["url"], headers=mine["headers"], content=two)).status_code, 200)
        late = await self.plain.put(theirs["url"], headers=theirs["headers"], content=b"theirs")
        self.assertEqual(late.status_code, 412, late.text)

        # Content that isn't what was promised, a condition left out, and a file that must be new.
        other = await self.upload("Props/other.usd", one, "none")
        wrong = await self.plain.put(other["url"], headers=other["headers"], content=two)
        self.assertEqual(wrong.status_code, 400, wrong.text)
        unconditional = {name: value for name, value in other["headers"].items() if name != "if-none-match"}
        self.assertEqual((await self.plain.put(other["url"], headers=unconditional, content=one)).status_code, 403)
        taken = await self.upload(path, one, "none")
        self.assertEqual((await self.plain.put(taken["url"], headers=taken["headers"], content=one)).status_code, 412)
        self.assertEqual((await self.store.get_small(self.bucket, path))[0], two)
        self.assertIsNone(await self.store.head(self.bucket, "Props/other.usd"))

        # What the index has of it came from the store: the hash that was promised, and who.
        for _ in range(150):
            (entry,) = (await self.api.get("/tree/Props/My Crate")).json()["entries"]
            if entry["size"] == len(two):
                break
            await asyncio.sleep(0.1)
        self.assertEqual((entry["size"], entry.get("sha256")), (len(two), hashlib.sha256(two).hexdigest()))
        self.assertEqual((await self.store.head(self.bucket, path)).metadata.get("by"), "anna")
        # Asked for again, there's nothing to send.
        self.assertEqual((await self.upload(path, two, "any")).get("exists"), True)

    async def test_a_move_and_a_delete_through_the_server(self) -> None:
        for name in ("a.usd", "b.usd", "c.usd"):
            await self.store.put_small(self.bucket, f"Props/Old/{name}", name.encode())
        self.assertEqual(await self.names("Props/Old", ["a.usd", "b.usd", "c.usd"]), ["a.usd", "b.usd", "c.usd"])

        moved = await self.api.post("/move", json={"from": "Props/Old/a.usd", "to": "Props/Old/renamed.usd"})
        self.assertEqual((moved.status_code, moved.json().get("state")), (200, "done"), moved.text)
        wanted = ["b.usd", "c.usd", "renamed.usd"]
        self.assertEqual(await self.names("Props/Old", wanted), wanted)

        started = await self.api.post("/move", json={"from": "Props/Old", "to": "Sets/New"})
        self.assertEqual(started.status_code, 202, started.text)
        for _ in range(300):
            job = (await self.api.get(f"/moves/{started.json()['id']}")).json()
            if job["state"] != "running":
                break
            await asyncio.sleep(0.1)
        self.assertEqual((job["state"], job["files"], job["removed"], job["failed"]), ("done", 3, 3, []), job)
        self.assertEqual(await self.names("Sets/New", wanted), wanted)
        self.assertEqual(await self.names("", ["Sets"]), ["Sets"])
        self.assertEqual((await self.store.get_small(self.bucket, "Sets/New/renamed.usd"))[0], b"a.usd")

        removed = await self.api.delete("/files/Sets/New/b.usd")
        self.assertEqual((removed.status_code, removed.json().get("marker")), (200, True), removed.text)
        self.assertEqual(await self.names("Sets/New", ["c.usd", "renamed.usd"]), ["c.usd", "renamed.usd"])
        # The marker removed in the store, as an S3 tool can, and the file is back.
        await self.store.delete(self.bucket, "Sets/New/b.usd", version=removed.json()["version"])
        self.assertEqual(await self.names("Sets/New", wanted), wanted)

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
