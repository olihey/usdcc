"""A server on the S3 store in memory, for the tests of the API.

The application is called as a server calls it, with no socket between. The store's posts are
handed over by deliver(), so a test says when an event arrives, and whether twice.
"""

from __future__ import annotations

import hashlib
import tempfile
import unittest
from datetime import UTC, datetime
from pathlib import Path

import httpx
from fake_store import FakeS3

from usdcc_assetserver.api.app import Settings, create_app
from usdcc_assetserver.auth import Users
from usdcc_assetserver.index.sqlite import SqliteIndex
from usdcc_assetserver.library import Libraries
from usdcc_assetserver.sigv4 import Keys
from usdcc_assetserver.store import Store

KEYS = Keys("fake-access-key", "fake-secret-key")
ARN = "arn:fake:sqs::primary:webhook"
STORE_TOKEN = "the-stores-token"
SHOW = "/api/v1/libraries/show"


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def md5_etag(data: bytes) -> str:
    return f'"{hashlib.md5(data, usedforsecurity=False).hexdigest()}"'


class Server(unittest.IsolatedAsyncioTestCase):
    """A store with the libraries "show" and "other", a server on it, and anna who may read "show"."""

    folder_limit = 1000

    def setUp(self) -> None:
        self.now = datetime(2026, 12, 11, 10, 15, tzinfo=UTC)
        self.posts: list[bytes] = []
        self.fake = FakeS3(KEYS, clock=lambda: self.now, on_event=self.posts.append)
        self.to_store = httpx.AsyncClient(transport=self.fake.transport())
        # What an artist's machine is to the store: no login, only a URL.
        self.plain = httpx.AsyncClient(transport=self.fake.transport())
        self.store = Store(
            "http://127.0.0.1:9000",
            KEYS,
            public_url="https://store.studio.test",
            client=self.to_store,
            clock=lambda: self.now,
        )
        state = tempfile.TemporaryDirectory()
        self.addCleanup(state.cleanup)
        self.users = Users(Path(state.name) / "users.json")
        self.token = self.users.add("anna", "show", ["read"])
        self.index = SqliteIndex(":memory:")
        self.addCleanup(self.index.close)
        self.libraries = self.some_libraries(self.index)
        self.app = create_app(
            self.libraries, self.users, Settings(events_token=STORE_TOKEN, folder_limit=self.folder_limit)
        )
        self.api = self.a_client(self.token)
        self.nobody = self.a_client("")

    async def asyncSetUp(self) -> None:
        for name in ("show", "other"):
            await self.store.make_library(name, events=ARN)
        await self.libraries.start()

    async def asyncTearDown(self) -> None:
        await self.libraries.stop()
        for client in (self.api, self.nobody, self.plain, self.to_store):
            await client.aclose()

    def some_libraries(self, index: SqliteIndex) -> Libraries:
        return Libraries(self.store, index, ["show", "other"], clock=lambda: self.now.timestamp(), scan_hours=0)

    def a_client(self, token: str) -> httpx.AsyncClient:
        headers = {"Authorization": f"Bearer {token}"} if token else {}
        return httpx.AsyncClient(
            transport=httpx.ASGITransport(app=self.app), base_url="https://assets.studio.test", headers=headers
        )

    async def post_event(self, body: bytes | str, token: str = STORE_TOKEN) -> httpx.Response:
        return await self.nobody.post("/store-events", content=body, headers={"Authorization": f"Bearer {token}"})

    async def deliver(self, *, again: bool = False) -> list[int]:
        """Hands the store's posts so far to the server. Answers how many events each was news of."""
        posts, applied = list(self.posts), []
        if not again:
            self.posts.clear()
        for post in posts:
            answered = await self.post_event(post)
            self.assertEqual(answered.status_code, 200, answered.text)
            applied.append(answered.json()["applied"])
        return applied

    async def write(self, path: str, data: bytes = b"#usda 1.0\n", library: str = "show") -> None:
        await self.store.put_small(library, path, data)

    async def names(self, folder: str = "", **query: object) -> list[str]:
        answered = await self.api.get(f"{SHOW}/tree/{folder}", params=query)
        self.assertEqual(answered.status_code, 200, answered.text)
        return [entry["name"] + ("/" if entry["folder"] else "") for entry in answered.json()["entries"]]

    def refused(self, answered: httpx.Response, status: int, code: str) -> str:
        """That the answer is that refusal, said as every refusal is. Answers its sentence."""
        self.assertEqual(answered.status_code, status, answered.text)
        body = answered.json()
        self.assertEqual((sorted(body), body["code"]), (["code", "message"], code), answered.text)
        self.assertTrue(body["message"])
        return body["message"]
