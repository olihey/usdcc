"""The index kept equal to the store: by the store's events, and by a scan
(docs/in-progress/ASSET_SERVER.md §8.1), on the S3 store in memory."""

from __future__ import annotations

import sys
import unittest
from datetime import timedelta
from pathlib import Path

import httpx

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))

from api_server import ARN, SHOW, Server, sha256

from usdcc_assetserver.api.app import Settings, create_app
from usdcc_assetserver.index.sqlite import SqliteIndex
from usdcc_assetserver.library import Libraries, NoLibrary


class StoreEvents(Server):
    async def test_only_the_store_posts_them(self) -> None:
        await self.write("Props/Crate.usd")
        (post,) = self.posts
        self.refused(await self.nobody.post("/store-events", content=post), 403, "not_allowed")
        self.refused(await self.post_event(post, "wrong"), 403, "not_allowed")
        self.refused(await self.post_event(post, self.token), 403, "not_allowed")
        self.assertEqual(await self.names(), [])
        self.refused(await self.post_event("not json"), 400, "bad_request")
        self.refused(await self.post_event("{}"), 400, "bad_request")
        self.assertEqual((await self.post_event(post)).json(), {"applied": 1})

    async def test_a_server_with_no_token_for_the_store_takes_none(self) -> None:
        app = create_app(self.libraries, self.users, Settings())
        async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url="http://server.test") as client:
            for headers in ({}, {"Authorization": "Bearer "}, {"Authorization": "Bearer"}):
                answered = await client.post("/store-events", content=b'{"Records": []}', headers=headers)
                self.assertEqual(answered.status_code, 403, headers)

    async def test_an_event_twice_and_one_that_comes_late(self) -> None:
        await self.write("Props/Crate.usd", b"one")
        self.assertEqual(await self.deliver(again=True), [1])
        self.assertEqual(await self.deliver(again=True), [0])
        (first,) = self.posts
        self.posts.clear()
        await self.write("Props/Crate.usd", b"second")
        self.assertEqual(await self.deliver(), [1])
        # The first write's event once more, after the second's.
        self.assertEqual((await self.post_event(first)).json(), {"applied": 0})
        (entry,) = (await self.api.get(f"{SHOW}/tree/Props")).json()["entries"]
        self.assertEqual((entry["size"], entry["sha256"]), (6, sha256(b"second")))

    async def test_a_delete_and_a_version_brought_back(self) -> None:
        await self.write("Props/Crate/Crate.usd", b"one")
        await self.write("Props/Barrel.usd")
        removed = await self.store.delete("show", "Props/Crate/Crate.usd")
        self.assertEqual(await self.deliver(), [1, 1, 1])
        # The file is gone, and the folder that held nothing else with it.
        self.assertEqual(await self.names("Props"), ["Barrel.usd"])
        self.refused(await self.api.get(f"{SHOW}/files/Props/Crate/Crate.usd"), 404, "not_found")
        self.refused(await self.api.get(f"{SHOW}/tree/Props/Crate"), 404, "not_found")

        # The delete's marker removed: the version under it is the newest again.
        await self.store.delete("show", "Props/Crate/Crate.usd", version=removed.version)
        self.assertEqual(await self.deliver(), [1])
        (entry,) = (await self.api.get(f"{SHOW}/tree/Props/Crate")).json()["entries"]
        self.assertEqual((entry["name"], entry["sha256"]), ("Crate.usd", sha256(b"one")))

    async def test_events_of_other_buckets_are_nothing_to_it(self) -> None:
        await self.store.make_library("elsewhere", events=ARN)
        await self.store.put_small("elsewhere", "a.usd", b"x")
        self.assertEqual(await self.deliver(), [0])
        self.assertEqual(self.index.count("elsewhere"), 0)

    async def test_a_store_that_cant_be_asked_gets_its_event_again(self) -> None:
        await self.write("Props/Crate.usd")
        await self.deliver()
        await self.store.delete("show", "Props/Crate.usd")
        (post,) = self.posts
        # What a delete left is asked of the store. While that fails, the event isn't taken.
        self.fake.broken = True
        with self.assertLogs("usdcc_assetserver", "WARNING") as logged:
            said = self.refused(await self.post_event(post), 502, "store_refused")
        self.fake.broken = False
        # The store's own words are for the log, not for whoever called.
        self.assertIn("InternalError", logged.output[0])
        self.assertNotIn("InternalError", said)
        self.assertEqual(await self.names("Props"), ["Crate.usd"])
        self.assertEqual((await self.post_event(post)).json(), {"applied": 1})
        self.assertEqual(await self.names(), [])


class Scans(Server):
    async def test_the_index_deleted_is_built_again_equal(self) -> None:
        for i in range(30):
            await self.write(f"Props/Item{i % 7}/file{i}.usd", f"content {i}".encode())
        await self.write("Props/Item3/file3.usd", b"written again")
        await self.store.delete("show", "Props/Item5/file5.usd")
        await self.write(".asset_info/assets.json", b"{}")
        await self.deliver()

        again = SqliteIndex(":memory:")
        self.addCleanup(again.close)
        await self.some_libraries(again).start()

        def what(index: SqliteIndex) -> list[tuple[str, int, str, float]]:
            return [(f.path, f.size, f.etag, f.time) for f in index.below("show", "", most=1000) or []]

        self.assertEqual(len(what(self.index)), 30)
        self.assertEqual(what(again), what(self.index))
        for folder in ("", "Props", "Props/Item3", "Props/Item5", ".asset_info"):
            self.assertEqual(again.folder("show", folder), self.index.folder("show", folder), folder)
        names = [[entry.name for entry in index.page("show", "Props", hidden=True)[0]] for index in (again, self.index)]
        self.assertEqual(names[0], names[1])
        # And a scan of the index that followed the events finds nothing to do.
        found = await self.libraries.scan("show")
        self.assertEqual((found.files, found.added, found.changed, found.removed), (30, 0, 0, 0))

    async def test_what_no_event_told_of_a_scan_finds(self) -> None:
        await self.write("Props/told.usd")
        await self.write("Props/told-and-gone.usd")
        await self.deliver()
        await self.write("Props/told.usd", b"changed with no event")
        await self.write("Props/untold.usd")
        await self.store.delete("show", "Props/told-and-gone.usd")
        self.posts.clear()
        self.assertEqual(await self.names("Props"), ["told-and-gone.usd", "told.usd"])
        # A scan trusts an event of the moment it began over its own listing. This one is later.
        self.now += timedelta(minutes=1)
        found = await self.libraries.scan("show")
        self.assertEqual((found.files, found.added, found.changed, found.removed), (2, 1, 1, 1))
        self.assertEqual(await self.names("Props"), ["told.usd", "untold.usd"])
        (told, _) = (await self.api.get(f"{SHOW}/tree/Props")).json()["entries"]
        self.assertEqual(told["size"], len(b"changed with no event"))


class Starting(Server):
    async def test_a_library_the_store_hasnt(self) -> None:
        missing = Libraries(self.store, self.index, ["show", "not-made"], scan_hours=0)
        with self.assertRaises(NoLibrary) as raised:
            await missing.check()
        self.assertIn("setup --library not-made", str(raised.exception))
        self.fake.buckets["other"].versioning = False
        with self.assertRaises(NoLibrary) as raised:
            await self.libraries.check()
        self.assertIn("keeps no versions", str(raised.exception))

    async def test_it_scans_once_and_then_trusts_its_index(self) -> None:
        await self.write("Props/Crate.usd")
        self.posts.clear()
        index = SqliteIndex(":memory:")
        self.addCleanup(index.close)
        await self.some_libraries(index).start()
        self.assertEqual(index.count("show"), 1)
        # Started again on the same index: what happened meanwhile is the events' to say.
        await self.write("Props/Barrel.usd")
        await self.some_libraries(index).start()
        self.assertEqual(index.count("show"), 1)


if __name__ == "__main__":
    unittest.main()
