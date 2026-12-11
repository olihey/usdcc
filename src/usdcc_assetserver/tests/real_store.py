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
import atexit
import os
import secrets
import threading
import unittest
from collections.abc import Callable
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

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


class Receiver:
    """Where the store's webhook posts, on a thread of its own for the whole run.

    Not a server per test: the store posts when it likes, a bucket's last events after the test
    that made it is over, and a connection that meets a server being closed is noise in the log.
    """

    def __init__(self, port: int) -> None:
        self.port = port
        self.posts: list[bytes] = []
        self._server: ThreadingHTTPServer | None = None

    def start(self) -> None:
        if self._server is not None:
            return
        posts = self.posts

        class Handler(BaseHTTPRequestHandler):
            def _answer(self) -> None:
                self.send_response(200)
                self.send_header("Content-Length", "0")
                self.end_headers()

            def do_POST(self) -> None:
                body = self.rfile.read(int(self.headers.get("Content-Length", "0") or 0))
                if body:
                    posts.append(body)
                self._answer()

            # The store's probe before it posts is a HEAD of "/".
            do_HEAD = _answer
            do_GET = _answer

            def log_message(self, format: str, *args: object) -> None:
                pass

        # Every address: the store is in a container, and reaches this machine from outside it.
        self._server = ThreadingHTTPServer(("0.0.0.0", self.port), Handler)  # noqa: S104
        self._server.daemon_threads = True
        threading.Thread(target=self._server.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True).start()

    def stop(self) -> None:
        if self._server is not None:
            self._server.shutdown()
            self._server.server_close()
            self._server = None


RECEIVER = Receiver(EVENTS_PORT)
atexit.register(RECEIVER.stop)


class RealStore(unittest.IsolatedAsyncioTestCase):
    """A bucket of the test's own in the store, removed after, and the store's webhook listened to."""

    has_events = bool(EVENTS_ARN and EVENTS_PORT)

    async def asyncSetUp(self) -> None:
        self.store = Store(STORE_URL, store_keys())
        # A client with no login: what an artist's machine is to the store.
        self.plain = httpx.AsyncClient(timeout=30.0)
        self.bucket = f"usdcc-test-{secrets.token_hex(6)}"
        self.events = EVENTS_ARN if self.has_events else ""
        # Every post of the run; a test looks for its own bucket's.
        self.posts = RECEIVER.posts
        await self.listen()
        await self.store.make_library(self.bucket, events=self.events)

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
        # A test that stopped listening leaves the next one a receiver.
        await self.listen()

    async def listen(self) -> None:
        if self.has_events:
            RECEIVER.start()

    async def stop_listening(self) -> None:
        # In a thread: it waits for the server's loop to end.
        await asyncio.to_thread(RECEIVER.stop)

    def own_events(self) -> list[StoreEvent]:
        """What the store has posted of this test's bucket so far."""
        return [
            event for post in list(self.posts) for event in stores.parse_events(post) if event.bucket == self.bucket
        ]

    async def pass_seconds(self, seconds: float) -> None:
        await asyncio.sleep(seconds)

    async def events_where(
        self, wanted: Callable[[StoreEvent], bool], count: int, seconds: float = 10
    ) -> list[StoreEvent]:
        """This bucket's events that `wanted` takes, once there are `count`, in the store's order."""
        events: list[StoreEvent] = []
        for _ in range(int(seconds * 10)):
            events = [event for event in self.own_events() if wanted(event)]
            if len(events) >= count:
                break
            await asyncio.sleep(0.1)
        posted = [post for post in list(self.posts) if self.bucket.encode() in post]
        self.assertEqual(len(events), count, f"events within {seconds} seconds, of the posts {posted}")
        return sorted(events, key=lambda event: event.sequencer)

    async def events_of(self, key: str, count: int) -> list[StoreEvent]:
        return await self.events_where(lambda event: event.key == key, count)
