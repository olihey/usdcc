"""Revisions of an item: publishing, the list, labels, and reading a pinned path
(docs/ASSET_SERVER.md §6, docs/ASSET_SERVER_IMPLEMENTATION.md §7)."""

from __future__ import annotations

import asyncio
import sys
import unittest
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))

from api_server import SHOW, sha256
from test_api_writing import Writer

CRATE = "Props/Crate"
ONE = b"#usda 1.0\n(the crate)\n"
TWO = b"#usda 1.0\n(the crate, with a lid)\n"
TEX = b"\x89PNG wood"


class Revisions(Writer):
    """wim may write and move labels in "show"; anna may only read it."""

    def setUp(self) -> None:
        super().setUp()
        self.lea = self.a_client(self.users.add("lea", "show", ["read", "write", "labels"]))

    async def asyncTearDown(self) -> None:
        await self.lea.aclose()
        await super().asyncTearDown()

    async def a_crate(self) -> None:
        await self.save(f"{CRATE}/crate.usda", ONE)
        await self.save(f"{CRATE}/tex/wood.png", TEX)

    async def publish(self, item: str = CRATE, note: str = "", client=None) -> dict:
        answered = await (client or self.wim).post(f"{SHOW}/revisions/{item}", json={"note": note})
        self.assertEqual(answered.status_code, 201, answered.text)
        await self.deliver()
        return answered.json()

    async def head(self, path: str):
        return await self.api.head(f"{SHOW}/files/{path}")

    async def test_publish_lists_and_pins_what_was_there(self) -> None:
        await self.a_crate()
        first = await self.publish(note="first look")
        self.assertEqual((first["revision"], first["by"], first["note"], first["labels"]), (1, "wim", "first look", []))
        self.assertEqual(first["files"], 2)

        # A save after it changes the newest only: the pinned path still reads what was published.
        await self.save(f"{CRATE}/crate.usda", TWO)
        self.assertEqual((await self.publish())["revision"], 2)

        history = (await self.api.get(f"{SHOW}/revisions/{CRATE}")).json()
        self.assertEqual([revision["revision"] for revision in history["revisions"]], [2, 1])
        self.assertEqual((history["item"], history["labels"]), (CRATE, {}))

        pinned = await self.head(f"{CRATE}@1/crate.usda")
        self.assertEqual(pinned.status_code, 200, pinned.text)
        self.assertEqual((pinned.headers["x-usdcc-sha256"], pinned.headers["x-usdcc-revision"]), (sha256(ONE), "1"))
        self.assertIn("immutable", pinned.headers["cache-control"])
        self.assertEqual((await self.head(f"{CRATE}/crate.usda")).headers["x-usdcc-sha256"], sha256(TWO))

        # GET sends the store's URL of that version.
        answered = await self.api.get(f"{SHOW}/files/{CRATE}@1/crate.usda", follow_redirects=False)
        self.assertEqual(answered.status_code, 307, answered.text)
        url = answered.headers["location"]
        version = parse_qs(urlsplit(url).query)["versionId"][0]
        self.assertEqual((await self.plain.get(url)).content, ONE)
        self.assertTrue(version)

        # A pinned folder lists the revision's files, and its URLs come together.
        self.assertEqual(await self.names(f"{CRATE}@1"), ["crate.usda", "tex/"])
        self.assertEqual(await self.names(f"{CRATE}@1/tex"), ["wood.png"])
        self.assertEqual((await self.head(f"{CRATE}@1")).headers["x-usdcc-kind"], "folder")
        urls = (await self.api.post(f"{SHOW}/urls", json={"folder": f"{CRATE}@1"})).json()
        self.assertEqual(
            sorted(file["path"] for file in urls["files"]), [f"{CRATE}@1/crate.usda", f"{CRATE}@1/tex/wood.png"]
        )
        for file in urls["files"]:
            if file["path"].endswith("crate.usda"):
                self.assertEqual((await self.plain.get(file["url"])).content, ONE)
        urls = (
            await self.api.post(f"{SHOW}/urls", json={"paths": [f"{CRATE}@1/crate.usda", f"{CRATE}@9/crate.usda"]})
        ).json()
        self.assertEqual(
            ([file["path"] for file in urls["files"]], urls["missing"]),
            (
                [f"{CRATE}@1/crate.usda"],
                [f"{CRATE}@9/crate.usda"],
            ),
        )

        # A revision that isn't there, a file it doesn't have.
        self.refused(await self.api.get(f"{SHOW}/tree/{CRATE}@3"), 404, "no_revision")
        self.assertEqual((await self.head(f"{CRATE}@1/nothing.usda")).status_code, 404)

    async def test_labels_move_and_the_list_says_where(self) -> None:
        await self.a_crate()
        await self.publish()
        await self.save(f"{CRATE}/crate.usda", TWO)
        await self.publish()
        # Only those with the labels right.
        self.refused(await self.wim.put(f"{SHOW}/labels/approved/{CRATE}", json={"revision": 1}), 403, "not_allowed")
        answered = await self.lea.put(f"{SHOW}/labels/approved/{CRATE}", json={"revision": 1})
        self.assertEqual(answered.status_code, 200, answered.text)
        self.assertEqual((answered.json()["label"], answered.json()["by"]), ("approved", "lea"))
        await self.deliver()

        self.assertEqual((await self.head(f"{CRATE}@approved/crate.usda")).headers["x-usdcc-sha256"], sha256(ONE))
        labelled = await self.head(f"{CRATE}@approved/crate.usda")
        self.assertEqual(labelled.headers["x-usdcc-revision"], "1")
        # A label moves: the same path, another revision, and nothing says it's for ever.
        await self.lea.put(f"{SHOW}/labels/approved/{CRATE}", json={"revision": 2})
        await self.deliver()
        labelled = await self.head(f"{CRATE}@approved/crate.usda")
        self.assertEqual((labelled.headers["x-usdcc-revision"], labelled.headers["x-usdcc-sha256"]), ("2", sha256(TWO)))
        self.assertNotIn("immutable", labelled.headers.get("cache-control", ""))

        history = (await self.api.get(f"{SHOW}/revisions/{CRATE}")).json()
        self.assertEqual(history["labels"], {"approved": 2})
        self.assertEqual([revision["labels"] for revision in history["revisions"]], [["approved"], []])

        self.refused(await self.lea.put(f"{SHOW}/labels/approved/{CRATE}", json={"revision": 7}), 404, "no_revision")
        self.refused(await self.lea.put(f"{SHOW}/labels/Approved!/{CRATE}", json={"revision": 1}), 400, "bad_label")
        self.assertEqual((await self.lea.delete(f"{SHOW}/labels/approved/{CRATE}")).status_code, 204)
        await self.deliver()
        self.assertEqual((await self.lea.delete(f"{SHOW}/labels/approved/{CRATE}")).status_code, 404)
        self.refused(await self.api.get(f"{SHOW}/tree/{CRATE}@approved"), 404, "no_revision")

    async def test_the_history_of_a_path_says_its_item(self) -> None:
        await self.a_crate()
        await self.save("loose.usda", ONE)

        async def item(path: str) -> tuple[str, int]:
            answered = await self.api.get(f"{SHOW}/revisions/{path}")
            self.assertEqual(answered.status_code, 200, answered.text)
            return answered.json()["item"], len(answered.json()["revisions"])

        # Before it's published: what publishing would make an item of.
        self.assertEqual(await item(f"{CRATE}/crate.usda"), (CRATE, 0))
        self.assertEqual(await item(f"{CRATE}/tex/wood.png"), (f"{CRATE}/tex", 0))
        self.assertEqual(await item("loose.usda"), ("", 0))
        await self.publish()
        # Then the item, from anywhere in it, pinned or not.
        for path in (CRATE, f"{CRATE}/crate.usda", f"{CRATE}/tex/wood.png", f"{CRATE}@1/tex/wood.png", f"{CRATE}/tex"):
            self.assertEqual(await item(path), (CRATE, 1), path)
        # A file not there yet in an item is in it; nowhere else, nothing.
        self.assertEqual(await item(f"{CRATE}/new.usda"), (CRATE, 1))
        self.refused(await self.api.get(f"{SHOW}/revisions/Nowhere/nothing.usda"), 404, "not_found")

    async def test_a_pinned_path_is_never_written(self) -> None:
        await self.a_crate()
        await self.publish()
        answered = await self.wim.post(
            f"{SHOW}/uploads",
            json={"files": [{"path": f"{CRATE}@1/crate.usda", "size": 3, "sha256": sha256(b"new"), "base": "any"}]},
        )
        self.refused(answered, 400, "pinned")
        self.refused(await self.wim.request("DELETE", f"{SHOW}/files/{CRATE}@1/crate.usda"), 400, "pinned")

    async def test_what_cant_be_published(self) -> None:
        await self.a_crate()
        # Not by a reader.
        self.refused(await self.api.post(f"{SHOW}/revisions/{CRATE}", json={}), 403, "not_allowed")
        self.refused(await self.wim.post(f"{SHOW}/revisions/Props/Nothing", json={}), 404, "not_found")
        self.refused(await self.wim.post(f"{SHOW}/revisions/{CRATE}/crate.usda", json={}), 400, "not_a_folder")
        await self.publish()
        # Not inside an item, nor around one.
        self.refused(await self.wim.post(f"{SHOW}/revisions/{CRATE}/tex", json={}), 409, "in_an_item")
        self.refused(await self.wim.post(f"{SHOW}/revisions/Props", json={}), 409, "has_items")
        # The revisions are the item's own and not files of it.
        self.assertEqual(await self.names(CRATE), ["crate.usda", "tex/"])

    async def test_two_publish_at_once_and_each_gets_a_number(self) -> None:
        await self.a_crate()
        answers = await asyncio.gather(
            *(self.wim.post(f"{SHOW}/revisions/{CRATE}", json={"note": str(n)}) for n in range(3))
        )
        self.assertEqual([answered.status_code for answered in answers], [201] * 3)
        self.assertEqual(sorted(answered.json()["revision"] for answered in answers), [1, 2, 3])


if __name__ == "__main__":
    unittest.main()
