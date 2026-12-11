"""That the timing script of tests/store still runs, on a few files and the S3 store in memory.
Its numbers mean nothing here."""

from __future__ import annotations

import asyncio
import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

import httpx

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))

from fake_store import FakeS3

from usdcc_assetserver.sigv4 import Keys
from usdcc_assetserver.store import Store

_spec = importlib.util.spec_from_file_location("time_keys", Path(__file__).resolve().parent / "store" / "time_keys.py")
assert _spec is not None and _spec.loader is not None
time_keys = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(time_keys)


class TimeKeys(unittest.IsolatedAsyncioTestCase):
    async def test_it_fills_measures_and_empties(self) -> None:
        # The store in memory answers without ever waiting, so a thousand calls are one step
        # of the loop: nothing to warn about.
        asyncio.get_running_loop().slow_callback_duration = 30
        keys = Keys("access", "secret")
        fake = FakeS3(keys)
        async with httpx.AsyncClient(transport=fake.transport()) as client:
            store = Store("http://127.0.0.1:9000", keys, client=client)
            await store.make_library("usdcc-time-test")
            await time_keys.fill(store, "usdcc-time-test", 1234)
            with tempfile.TemporaryDirectory() as state:
                timed = await time_keys.measure(store, "usdcc-time-test", Path(state))
            self.assertEqual(timed["files"], 1234)
            self.assertEqual(
                sorted(timed),
                sorted(
                    [
                        "files",
                        "the store's listing",
                        "a scan into an empty index",
                        "/tree to the last page",
                        "the last page of /tree",
                        "the facts of one file",
                    ]
                ),
            )
            await time_keys.empty(store, "usdcc-time-test")
            self.assertNotIn("usdcc-time-test", fake.buckets)


if __name__ == "__main__":
    unittest.main()
