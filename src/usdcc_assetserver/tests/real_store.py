"""A real store for the tests that want one, named by the environment.

    USDCC_ASSETSERVER_TEST_STORE              http://127.0.0.1:9000
    USDCC_ASSETSERVER_TEST_STORE_ACCESS_KEY   an account that may make and remove buckets
    USDCC_ASSETSERVER_TEST_STORE_SECRET_KEY
    USDCC_ASSETSERVER_TEST_STORE_REGION       us-east-1 unless set
    USDCC_ASSETSERVER_TEST_EVENTS             the store's name for its webhook (an ARN); and
    USDCC_ASSETSERVER_TEST_EVENTS_PORT        the port that webhook posts to on this machine

Without the last two, tests of events are skipped. CI sets all six for RustFS in a container
(.github/workflows/assetserver.yml); the README says how to on a machine of one's own.
"""

from __future__ import annotations

import asyncio
import os
import secrets
import unittest
from collections.abc import Callable

import httpx

from usdcc_assetserver import store as stores
from usdcc_assetserver.sigv4 import Keys
from usdcc_assetserver.store import Store, StoreEvent

STORE_URL = os.environ.get("USDCC_ASSETSERVER_TEST_STORE", "")
EVENTS_ARN = os.environ.get("USDCC_ASSETSERVER_TEST_EVENTS", "")
EVENTS_PORT = int(os.environ.get("USDCC_ASSETSERVER_TEST_EVENTS_PORT", "0") or 0)

needs_store = unittest.skipUnless(STORE_URL, "USDCC_ASSETSERVER_TEST_STORE names no store")


def store_keys() -> Keys:
    return Keys(
        os.environ["USDCC_ASSETSERVER_TEST_STORE_ACCESS_KEY"],
        os.environ["USDCC_ASSETSERVER_TEST_STORE_SECRET_KEY"],
        os.environ.get("USDCC_ASSETSERVER_TEST_STORE_REGION", "us-east-1"),
    )


class RealStore(unittest.IsolatedAsyncioTestCase):
    """A bucket of the test's own in the store, removed after, and the store's webhook listened to."""

    has_events = bool(EVENTS_ARN and EVENTS_PORT)

    async def asyncSetUp(self) -> None:
        self.store = Store(STORE_URL, store_keys())
        # A client with no login: what an artist's machine is to the store.
        self.plain = httpx.AsyncClient(timeout=30.0)
        self.bucket = f"usdcc-test-{secrets.token_hex(6)}"
        self.posts: list[bytes] = []
        self.receiver: asyncio.Server | None = None
        await self.listen()
        await self.store.make_library(self.bucket, events=EVENTS_ARN if self.has_events else "")

    async def asyncTearDown(self) -> None:
        # Every version and marker, then the bucket.
        while True:
            answered = await self.store.request("GET", f"/{self.bucket}", query=[("versions", "")])
            found = stores._xml(answered.content)
            rows = [
                (stores._child(node, "Key"), stores._child(node, "VersionId"))
                for node in (found if found is not None else [])
                if stores._local(node.tag) in ("Version", "DeleteMarker")
            ]
            if not rows:
                break
            for key, version in rows:
                await self.store.delete(self.bucket, key, version=version)
        await self.store.request("DELETE", f"/{self.bucket}")
        await self.plain.aclose()
        await self.store.close()
        await self.stop_listening()

    async def listen(self) -> None:
        if self.has_events and self.receiver is None:
            # Every address: the store is in a container, and reaches this machine from outside it.
            self.receiver = await asyncio.start_server(self._receive, "0.0.0.0", EVENTS_PORT)  # noqa: S104

    async def stop_listening(self) -> None:
        if self.receiver is not None:
            self.receiver.close()
            await self.receiver.wait_closed()
            self.receiver = None

    async def _receive(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        # The store's webhook: a request, its body kept, and "200" said. Its probe is a HEAD of "/".
        try:
            head = await reader.readuntil(b"\r\n\r\n")
            length = 0
            for line in head.split(b"\r\n")[1:]:
                name, _, value = line.partition(b":")
                if name.strip().lower() == b"content-length":
                    length = int(value.strip())
            if length:
                self.posts.append(await reader.readexactly(length))
            writer.write(b"HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
            await writer.drain()
        except (asyncio.IncompleteReadError, asyncio.LimitOverrunError, ConnectionError, ValueError):
            pass
        finally:
            writer.close()

    async def pass_seconds(self, seconds: float) -> None:
        await asyncio.sleep(seconds)

    async def events_where(
        self, wanted: Callable[[StoreEvent], bool], count: int, seconds: float = 10
    ) -> list[StoreEvent]:
        """This bucket's events that `wanted` takes, once there are `count`, in the store's order."""
        events: list[StoreEvent] = []
        for _ in range(int(seconds * 10)):
            events = [
                event
                for post in self.posts
                for event in stores.parse_events(post)
                if event.bucket == self.bucket and wanted(event)
            ]
            if len(events) >= count:
                break
            await asyncio.sleep(0.1)
        self.assertEqual(len(events), count, f"events within {seconds} seconds, of the posts {self.posts}")
        return sorted(events, key=lambda event: event.sequencer)

    async def events_of(self, key: str, count: int) -> list[StoreEvent]:
        return await self.events_where(lambda event: event.key == key, count)
