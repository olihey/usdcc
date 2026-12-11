"""The command's `users`, `scan` and `serve`. The last one for real: a port of this machine,
with the S3 store in memory behind it."""

from __future__ import annotations

import argparse
import asyncio
import contextlib
import io
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import httpx

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))

from fake_store import FakeS3

from usdcc_assetserver import __main__ as command
from usdcc_assetserver.auth import TOKEN_PREFIX, Users
from usdcc_assetserver.index.sqlite import SqliteIndex
from usdcc_assetserver.sigv4 import Keys
from usdcc_assetserver.store import Store

KEYS = Keys("access", "secret")
STORE = "http://127.0.0.1:9000"


def run_main(*arguments: str) -> tuple[int, str, str]:
    """The command as from a shell: its exit code, what it printed, and what it said beside."""
    printed, said = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(printed), contextlib.redirect_stderr(said):
        code = command.main(list(arguments))
    return code, printed.getvalue(), said.getvalue()


class State(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.state = str(Path(folder.name) / "state")


class UsersCommand(State):
    def test_a_token_is_the_only_thing_printed(self) -> None:
        self.assertEqual(run_main("users", "list", "--state", self.state), (0, "No users yet.\n", ""))
        code, printed, said = run_main("users", "add", "anna", "--state", self.state, "--library", "show")
        self.assertEqual(code, 0, said)
        token = printed.strip()
        self.assertTrue(token.startswith(TOKEN_PREFIX) and "\n" not in token, printed)
        self.assertIn("shown this once", said)
        self.assertNotIn(token, said)
        anna = Users(Path(self.state) / command.USERS_FILE).find(token)
        # With a library and nothing said of what they may: read.
        self.assertEqual((anna.name, anna.rights("show")), ("anna", frozenset({"read"})))

    def test_list_and_remove(self) -> None:
        run_main("users", "add", "anna", "--state", self.state, "--library", "show", "--may", "read, write")
        run_main("users", "add", "anna", "--state", self.state, "--library", "*", "--may", "read")
        run_main("users", "add", "ben", "--state", self.state)
        code, printed, _ = run_main("users", "list", "--state", self.state)
        self.assertEqual(code, 0)
        self.assertEqual(
            printed.splitlines(),
            ["anna  (2 tokens)  *: read; show: read, write", "ben  (1 token)  may do nothing yet"],
        )
        self.assertNotIn(TOKEN_PREFIX, printed)
        self.assertEqual(run_main("users", "remove", "ben", "--state", self.state)[0], 0)
        code, _, said = run_main("users", "remove", "ben", "--state", self.state)
        self.assertEqual((code, said), (1, "There's no user 'ben'\n"))

    def test_what_cant_be_added_is_said(self) -> None:
        code, printed, said = run_main(
            "users", "add", "anna", "--state", self.state, "--library", "show", "--may", "fly"
        )
        self.assertEqual((code, printed), (1, ""))
        self.assertIn("'fly' isn't something a user may do", said)
        code, _, said = run_main("users", "add", "anna", "--state", self.state, "--may", "read")
        self.assertEqual(code, 1)
        self.assertIn("--library", said)


class WithAStore(unittest.IsolatedAsyncioTestCase):
    """The store in memory, with a library "show" of three files, and the keys in the environment."""

    async def asyncSetUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.state = Path(folder.name) / "state"
        self.fake = FakeS3(KEYS)
        self.client = httpx.AsyncClient(transport=self.fake.transport())
        self.addAsyncCleanup(self.client.aclose)
        self.store = Store(STORE, KEYS, client=self.client)
        await self.store.make_library("show")
        for path in ("Props/Crate/Crate.usd", "Props/Crate/textures/wood.png", "Props/Barrel.usd"):
            await self.store.put_small("show", path, path.encode())
        environment = mock.patch.dict(
            os.environ,
            {
                command.ACCESS_KEY_VARIABLE: KEYS.access_key,
                command.SECRET_KEY_VARIABLE: KEYS.secret_key,
                command.EVENTS_TOKEN_VARIABLE: "",
            },
        )
        environment.start()
        self.addCleanup(environment.stop)

    def parsed(self, name: str, *arguments: str) -> argparse.Namespace:
        return command.parser().parse_args([name, "--store", STORE, "--state", str(self.state), *arguments])


class ScanCommand(WithAStore):
    async def test_it_makes_the_index_and_says_what_was_different(self) -> None:
        said = await command.run(self.parsed("scan", "--library", "show"), self.client)
        self.assertEqual(said, "The library 'show' has 3 files: 3 the index didn't know, 0 changed, 0 gone.")
        await self.store.delete("show", "Props/Barrel.usd")
        await self.store.put_small("show", "Props/Crate/Crate.usd", b"changed")
        said = await command.run(self.parsed("scan", "--library", "show"), self.client)
        self.assertEqual(said, "The library 'show' has 2 files: 0 the index didn't know, 1 changed, 1 gone.")
        index = SqliteIndex(self.state / command.INDEX_FILE)
        self.addCleanup(index.close)
        self.assertEqual(index.count("show"), 2)

    async def test_a_library_that_isnt_one(self) -> None:
        for name, why in (("not-made", "setup --library not-made"), ("join", "invite link"), ("Sh", "can't be")):
            with self.assertRaises(command.Refused) as raised:
                await command.run(self.parsed("scan", "--library", name), self.client)
            self.assertIn(why, str(raised.exception))


class ServeCommand(WithAStore):
    async def serving(self, *arguments: str) -> str:
        """Starts `serve` on a port of this machine. Answers its address, and stops it after the test."""
        made: list = []
        here = ("--host", "127.0.0.1", "--port", "0", "--log-level", "error")
        parsed = self.parsed("serve", "--library", "show", *here, *arguments)
        task = asyncio.create_task(command.serve(parsed, self.client, made.append))

        async def stop() -> None:
            if made:
                made[0].should_exit = True
            self.assertEqual(await asyncio.wait_for(task, 10), "The server has stopped.")

        self.addAsyncCleanup(stop)
        for _ in range(200):
            if task.done():
                task.result()
            if made and made[0].started:
                break
            await asyncio.sleep(0.05)
        port = made[0].servers[0].sockets[0].getsockname()[1]
        return f"http://127.0.0.1:{port}"

    async def test_it_serves(self) -> None:
        token = Users(self.state / command.USERS_FILE).add("anna", "show", ["read"])
        with self.assertLogs("usdcc_assetserver", "WARNING") as logged:
            address = await self.serving("--store-public-url", "https://store.studio.test")
        # No token for the store's events was set, and it says what that means.
        self.assertIn("only follows the store by scans", logged.output[0])
        async with httpx.AsyncClient(base_url=address, headers={"Authorization": f"Bearer {token}"}) as api:
            info = (await api.get("/api/v1")).json()
            self.assertEqual((info["user"], info["libraries"][0]["url"]), ("anna", f"{address}/api/v1/libraries/show"))
            # The library was scanned as the server started.
            tree = (await api.get("/api/v1/libraries/show/tree/Props")).json()
            self.assertEqual([entry["name"] for entry in tree["entries"]], ["Barrel.usd", "Crate"])
            answered = await api.get("/api/v1/libraries/show/files/Props/Barrel.usd")
            self.assertEqual(answered.status_code, 307)
            url = answered.headers["location"]
            self.assertTrue(url.startswith("https://store.studio.test/show/Props/Barrel.usd?"), url)
            self.assertNotIn("server", answered.headers)
            self.assertEqual((await self.client.get(url)).content, b"Props/Barrel.usd")
            self.assertEqual((await api.get("/api/v1", headers={"Authorization": "Bearer no"})).status_code, 401)
            self.assertEqual((await api.post("/store-events", content=b"{}")).status_code, 403)
            # A user added while it runs is known without a restart.
            later = Users(self.state / command.USERS_FILE).add("ben", "show", ["read"])
            self.assertEqual((await api.get("/api/v1", headers={"Authorization": f"Bearer {later}"})).status_code, 200)

    async def test_the_stores_token_from_a_file(self) -> None:
        token_file = self.state.parent / "events-token"
        token_file.write_text("the-stores-token\n", encoding="utf-8")
        with self.assertLogs("usdcc_assetserver", "WARNING") as logged:
            address = await self.serving("--events-token-file", str(token_file))
        # The one warning left: nobody has a login yet.
        self.assertEqual(len(logged.output), 1, logged.output)
        self.assertIn("users add", logged.output[0])
        async with httpx.AsyncClient(base_url=address) as store:
            as_store = {"Authorization": "Bearer the-stores-token"}
            answered = await store.post("/store-events", content=b'{"Records": []}', headers=as_store)
            self.assertEqual((answered.status_code, answered.json()), (200, {"applied": 0}))
            self.assertEqual((await store.head("/")).status_code, 200)

    async def test_what_it_doesnt_start_with(self) -> None:
        for arguments, why in (
            (["--library", "not-made"], "setup --library not-made"),
            (["--library", "join"], "invite link"),
            (["--library", "show", "--certfile", "cert.pem"], "go together"),
            (["--library", "show", "--folder-limit", "0"], "at least 1"),
            (["--library", "show", "--events-token-file", str(self.state / "missing")], "can't be read"),
            (["--library", "show", "--store-public-url", "https://studio.test/store"], "no path"),
        ):
            with self.assertRaises(command.Refused) as raised:
                await command.serve(self.parsed("serve", *arguments), self.client)
            self.assertIn(why, str(raised.exception), arguments)


if __name__ == "__main__":
    unittest.main()
