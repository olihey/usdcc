"""The command: `setup`, and where the store's keys come from."""

from __future__ import annotations

import contextlib
import io
import json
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
from usdcc_assetserver.labels import LIST_KEY, labels_key
from usdcc_assetserver.library import why_not_a_name
from usdcc_assetserver.sigv4 import Keys
from usdcc_assetserver.store import Store

KEYS = Keys("access", "secret")
ARN = "arn:rustfs:sqs:us-east-1:primary:webhook"


class Names(unittest.TestCase):
    def test_what_a_library_can_be_called(self) -> None:
        for name in ("show", "show-2026", "abc", "a" * 63):
            self.assertEqual(why_not_a_name(name), "", name)
        for name in ("", "ab", "Show", "my_show", "show.a", "-show", "show-", "a" * 64, "sh ow"):
            self.assertIn("can't be a library's name", why_not_a_name(name), name)

    def test_join_is_peers(self) -> None:
        self.assertIn("invite link of Peers", why_not_a_name("join"))


class Commands(unittest.IsolatedAsyncioTestCase):
    """A store in memory, and its keys in the environment."""

    async def asyncSetUp(self) -> None:
        self.fake = FakeS3(KEYS)
        self.client = httpx.AsyncClient(transport=self.fake.transport())
        self.environment = mock.patch.dict(
            os.environ, {command.ACCESS_KEY_VARIABLE: KEYS.access_key, command.SECRET_KEY_VARIABLE: KEYS.secret_key}
        )
        self.environment.start()

    async def asyncTearDown(self) -> None:
        self.environment.stop()
        await self.client.aclose()

    async def run_setup(self, *arguments: str) -> str:
        parsed = command.parser().parse_args(["setup", "--store", "http://127.0.0.1:9000", *arguments])
        return await command.run(parsed, self.client)


class Setup(Commands):
    async def test_a_library_is_made_and_made_again(self) -> None:
        said = await self.run_setup("--library", "show", "--events", ARN)
        self.assertIn("'show' is there", said)
        self.assertIn(ARN, said)
        bucket = self.fake.buckets["show"]
        self.assertTrue(bucket.versioning)
        self.assertEqual(bucket.events, ARN)
        self.assertIn("'show' is there", await self.run_setup("--library", "show", "--events", ARN))

    async def test_made_again_without_events_it_says_what_the_store_still_does(self) -> None:
        await self.run_setup("--library", "show", "--events", ARN)
        said = await self.run_setup("--library", "show")
        self.assertIn(f"reported to {ARN}", said)
        self.assertEqual(self.fake.buckets["show"].events, ARN)

    async def test_without_events_it_says_so(self) -> None:
        said = await self.run_setup("--library", "show")
        self.assertIn("not reported", said)
        self.assertEqual(self.fake.buckets["show"].events, "")

    async def test_a_name_that_cant_be_is_refused_before_the_store_is_asked(self) -> None:
        for name in ("join", "My Show"):
            with self.assertRaises(command.Refused):
                await self.run_setup("--library", name)
        self.assertEqual(self.fake.requests, [])

    async def test_wrong_keys(self) -> None:
        wrong = mock.patch.dict(os.environ, {command.SECRET_KEY_VARIABLE: "another"})
        with wrong, self.assertRaises(command.Refused) as raised:
            await self.run_setup("--library", "show")
        self.assertIn("The store refused", str(raised.exception))
        self.assertNotIn("another", str(raised.exception))

    async def test_an_address_with_a_path(self) -> None:
        parsed = command.parser().parse_args(["setup", "--store", "https://studio.local/store", "--library", "show"])
        with self.assertRaises(command.Refused) as raised:
            await command.run(parsed, self.client)
        self.assertIn("no path", str(raised.exception))


class Labels(Commands):
    """`labels`: the list of a library's labels, kept in the store (docs/done/REVISION_LABELS.md §3.1)."""

    async def asyncSetUp(self) -> None:
        await super().asyncSetUp()
        await self.run_setup("--library", "show")
        state = tempfile.TemporaryDirectory()
        self.addCleanup(state.cleanup)
        self.state = state.name

    async def labels(self, *arguments: str) -> str:
        where = ["--store", "http://127.0.0.1:9000", "--library", "show"]
        if arguments[0] != "list":
            where += ["--state", self.state]
        return await command.run(command.parser().parse_args(["labels", *arguments, *where]), self.client)

    async def test_a_list_is_made_changed_and_said(self) -> None:
        said = await self.labels("list")
        self.assertIn("no list of its own", said)
        self.assertIn("approved  unique  needs labels", said)
        self.assertIn(
            "is a label", await self.labels("add", "review", "--needs", "write", "--description", "For the lead")
        )
        self.assertIn("is a label", await self.labels("add", "client", "--color", "blue"))
        # What the library had without a list is on it, first.
        self.assertEqual(
            (await self.labels("list")).splitlines(),
            [
                "approved  unique  needs labels",
                "review    shared  needs write   For the lead",
                "client    shared  needs labels  blue",
            ],
        )
        stored = json.loads(self.fake.buckets["show"].keys[LIST_KEY][-1].data)
        self.assertEqual([kind["name"] for kind in stored["labels"]], ["approved", "review", "client"])
        # One that's there is changed, in what's given only.
        self.assertIn("is changed", await self.labels("add", "review", "--unique", "--color", "amber"))
        self.assertIn("review    unique  needs write   amber  For the lead", await self.labels("list"))
        self.assertIn("is changed", await self.labels("add", "review", "--shared", "--color", "none"))
        self.assertIn("review    shared  needs write   For the lead", await self.labels("list"))
        self.assertIn("is retired", await self.labels("retire", "client"))
        self.assertIn("client    shared  needs labels  blue  retired", await self.labels("list"))
        # Added again, a retired one comes back.
        await self.labels("add", "client")
        self.assertNotIn("retired", await self.labels("list"))
        self.assertIn("off the list", await self.labels("remove", "client"))
        self.assertNotIn("client", await self.labels("list"))

    async def test_what_it_refuses(self) -> None:
        for name in ("Review", "newest"):
            with self.assertRaises(command.Refused) as raised:
                await self.labels("add", name)
            self.assertIn("can't be a label", str(raised.exception))
        for what in ("retire", "remove"):
            with self.assertRaises(command.Refused) as raised:
                await self.labels(what, "nothing")
            self.assertIn("isn't a label", str(raised.exception))
        # A label that's on a revision stays on the list: the store is scanned for it, each time.
        store = Store("http://127.0.0.1:9000", KEYS, client=self.client)
        on = {"format": "usdcc-labels", "version": 2, "labels": {"approved": [{"revision": 2}, {"revision": 1}]}}
        await store.put_small("show", labels_key("oli/test.usda"), json.dumps(on).encode())
        with self.assertRaises(command.Refused) as raised:
            await self.labels("remove", "approved")
        self.assertIn("retire it instead", str(raised.exception))
        await self.labels("add", "approved", "--shared")
        with self.assertRaises(command.Refused) as raised:
            await self.labels("add", "approved", "--unique")
        self.assertIn("more than one revision of 'oli/test.usda'", str(raised.exception))
        self.assertIn("is retired", await self.labels("retire", "approved"))


class StoreKeys(unittest.TestCase):
    def test_from_a_file(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            file = Path(folder) / "keys.json"
            file.write_text(json.dumps({"access_key": "a", "secret_key": "s"}), encoding="utf-8")
            if os.name == "posix":
                file.chmod(0o600)
            warned = io.StringIO()
            with contextlib.redirect_stderr(warned):
                keys = command.read_keys(str(file), "eu-central-1")
            self.assertEqual((keys.access_key, keys.secret_key, keys.region), ("a", "s", "eu-central-1"))
            self.assertEqual(warned.getvalue(), "")

    @unittest.skipUnless(os.name == "posix", "file modes are POSIX's")
    def test_a_file_others_can_read_is_warned_about(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            file = Path(folder) / "keys.json"
            file.write_text(json.dumps({"access_key": "a", "secret_key": "s"}), encoding="utf-8")
            file.chmod(0o644)
            warned = io.StringIO()
            with contextlib.redirect_stderr(warned):
                command.read_keys(str(file), "us-east-1")
            self.assertIn("chmod 600", warned.getvalue())

    def test_a_file_that_isnt_one(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            for text in ("", "not json", "[]", '{"access_key": "a"}', '{"access_key": "", "secret_key": "s"}'):
                file = Path(folder) / "keys.json"
                file.write_text(text, encoding="utf-8")
                with self.assertRaises(command.Refused, msg=text):
                    command.read_keys(str(file), "us-east-1")
            with self.assertRaises(command.Refused):
                command.read_keys(str(Path(folder) / "missing.json"), "us-east-1")

    def test_from_the_environment_or_not_at_all(self) -> None:
        with mock.patch.dict(os.environ, {command.ACCESS_KEY_VARIABLE: "a", command.SECRET_KEY_VARIABLE: "s"}):
            self.assertEqual(command.read_keys("", "us-east-1"), Keys("a", "s"))
        with mock.patch.dict(os.environ, clear=True), self.assertRaises(command.Refused) as raised:
            command.read_keys("", "us-east-1")
        self.assertIn("--store-keys", str(raised.exception))


class CommandLine(unittest.TestCase):
    def test_a_name_is_refused_before_the_keys_are_asked_for(self) -> None:
        said = io.StringIO()
        with mock.patch.dict(os.environ, clear=True), contextlib.redirect_stderr(said):
            code = command.main(["setup", "--store", "http://127.0.0.1:9", "--library", "join"])
        self.assertEqual(code, 1)
        self.assertIn("invite link of Peers", said.getvalue())

    def test_a_store_that_doesnt_answer_is_said_once(self) -> None:
        said = io.StringIO()
        keys = {command.ACCESS_KEY_VARIABLE: "a", command.SECRET_KEY_VARIABLE: "s"}
        with mock.patch.dict(os.environ, keys), contextlib.redirect_stderr(said):
            code = command.main(["setup", "--store", "http://127.0.0.1:9", "--library", "show"])
        self.assertEqual(code, 1)
        self.assertTrue(said.getvalue().startswith("The store at http://127.0.0.1:9 didn't answer"), said.getvalue())

    def test_a_refusal_is_a_sentence_and_exit_code_1(self) -> None:
        said = io.StringIO()
        with mock.patch.dict(os.environ, clear=True), contextlib.redirect_stderr(said):
            code = command.main(["setup", "--store", "http://127.0.0.1:9", "--library", "show"])
        self.assertEqual(code, 1)
        self.assertIn("The store's keys aren't given", said.getvalue())


if __name__ == "__main__":
    unittest.main()
