"""Revisions of a file: publishing a file or a folder's files, a file's history, labels, and
reading a pinned path (docs/done/FILE_REVISIONS.md §3)."""

from __future__ import annotations

import asyncio
import json
import sys
import unittest
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))

from api_server import SHOW, sha256
from test_api_writing import Writer

from usdcc_assetserver.revisions import Pinned, split_pin

OLI = "oli"
TEST = f"{OLI}/test.usda"
GEO = f"{OLI}/geo.usdc"
ONE = b"#usda 1.0\n(the crate)\n"
TWO = b"#usda 1.0\n(the crate, with a lid)\n"
THREE = b"#usda 1.0\n(the crate, open)\n"
MESH = b"PXR-USDC mesh"


class Pins(unittest.TestCase):
    def test_only_a_files_own_name_is_pinned(self) -> None:
        self.assertEqual(split_pin("oli/test.usda@3"), Pinned("oli/test.usda", "3"))
        self.assertEqual(split_pin("oli/test.usda@approved"), Pinned("oli/test.usda", "approved"))
        self.assertEqual(split_pin("loose.usda@1"), Pinned("loose.usda", "1"))
        for plain in (
            "oli/test.usda",
            "me@studio.txt",
            "tex/wood@2.png",
            "v@2",
            "oli@3/x.usda",
            "oli@3",
            "a./b@2",
            "x.usda@0",
            "x.usda@Approved",
            "x.usda@",
            "@3",
            "x.usda@1234567890",
        ):
            self.assertIsNone(split_pin(plain), plain)


class Publisher(Writer):
    """wim may write in "show", lea may move labels too; anna may only read it."""

    def setUp(self) -> None:
        super().setUp()
        self.lea = self.a_client(self.users.add("lea", "show", ["read", "write", "labels"]))

    async def asyncTearDown(self) -> None:
        await self.lea.aclose()
        await super().asyncTearDown()

    async def publish(self, path: str = TEST, note: str = "", files: list[str] | None = None, status: int = 201):
        asked: dict = {"note": note}
        if files is not None:
            asked["files"] = files
        answered = await self.wim.post(f"{SHOW}/revisions/{path}", json=asked)
        self.assertEqual(answered.status_code, status, answered.text)
        await self.deliver()
        return answered.json()

    async def head(self, path: str):
        return await self.api.head(f"{SHOW}/files/{path}")

    async def read(self, path: str) -> bytes:
        answered = await self.api.get(f"{SHOW}/files/{path}", follow_redirects=False)
        self.assertEqual(answered.status_code, 307, answered.text)
        return (await self.plain.get(answered.headers["location"])).content

    async def history(self, path: str) -> dict:
        answered = await self.api.get(f"{SHOW}/revisions/{path}")
        self.assertEqual(answered.status_code, 200, answered.text)
        return answered.json()


class Revisions(Publisher):
    """The library has no list of labels, and so `approved`, unique (test_api_labels.py has the rest)."""

    async def test_a_file_is_published_and_read_pinned(self) -> None:
        await self.save(TEST, ONE)
        done = await self.publish(note="first look")
        (first,) = done["published"]
        self.assertEqual(
            (first["file"], first["revision"], first["by"], first["note"], first["labels"]),
            (TEST, 1, "wim", "first look", []),
        )
        self.assertTrue(first["publish"])
        self.assertEqual(done["unchanged"], [])
        # Beside the file, and never listed with it.
        manifest = json.loads(await self.content(f"{OLI}/.asset_info/revisions/test.usda/1.json"))
        self.assertEqual(
            (manifest["format"], manifest["version"], manifest["file"], manifest["sha256"]),
            ("usdcc-revision", 2, TEST, sha256(ONE)),
        )
        self.assertNotIn("key", manifest)
        self.assertEqual(await self.names(OLI), ["test.usda"])

        # A save after it changes the newest only: the pinned path still reads what was published.
        await self.save(TEST, TWO)
        self.assertEqual((await self.publish())["published"][0]["revision"], 2)

        pinned = await self.head(f"{TEST}@1")
        self.assertEqual(pinned.status_code, 200, pinned.text)
        self.assertEqual(
            (pinned.headers["x-usdcc-kind"], pinned.headers["x-usdcc-sha256"], pinned.headers["x-usdcc-revision"]),
            ("file", sha256(ONE), "1"),
        )
        self.assertEqual(pinned.headers["x-usdcc-size"], str(len(ONE)))
        self.assertIn("immutable", pinned.headers["cache-control"])
        self.assertEqual((await self.head(TEST)).headers["x-usdcc-sha256"], sha256(TWO))

        # GET sends the store's URL of that version.
        answered = await self.api.get(f"{SHOW}/files/{TEST}@1", follow_redirects=False)
        self.assertTrue(parse_qs(urlsplit(answered.headers["location"]).query)["versionId"][0])
        self.assertEqual(await self.read(f"{TEST}@1"), ONE)
        self.assertEqual(await self.read(f"{TEST}@2"), TWO)

        # And by a label, which says which revision it's on now and isn't for ever.
        await self.lea.put(f"{SHOW}/labels/approved/{TEST}", json={"revision": 1})
        await self.deliver()
        labelled = await self.head(f"{TEST}@approved")
        self.assertEqual((labelled.headers["x-usdcc-revision"], labelled.headers["x-usdcc-sha256"]), ("1", sha256(ONE)))
        self.assertNotIn("immutable", labelled.headers.get("cache-control", ""))
        self.assertEqual(await self.read(f"{TEST}@approved"), ONE)

        # Many at once, each signed for its revision.
        asked = {"paths": [f"{TEST}@1", f"{TEST}@approved", f"{TEST}@9", f"{TEST}@nothing", TEST]}
        urls = (await self.api.post(f"{SHOW}/urls", json=asked)).json()
        self.assertEqual([file["path"] for file in urls["files"]], [f"{TEST}@1", f"{TEST}@approved", TEST])
        self.assertEqual(urls["missing"], [f"{TEST}@9", f"{TEST}@nothing"])
        self.assertEqual([(await self.plain.get(file["url"])).content for file in urls["files"]], [ONE, ONE, TWO])
        self.assertEqual(urls["files"][0]["sha256"], sha256(ONE))

        # A revision that isn't there, a label that isn't; no pinned folder.
        self.refused(await self.api.get(f"{SHOW}/files/{TEST}@3"), 404, "no_revision")
        self.refused(await self.api.get(f"{SHOW}/files/{TEST}@nothing"), 404, "no_revision")
        self.assertEqual((await self.head(f"{TEST}@3")).status_code, 404)
        self.refused(await self.api.get(f"{SHOW}/tree/{TEST}@1"), 404, "not_found")
        self.refused(await self.api.post(f"{SHOW}/urls", json={"folder": f"{OLI}@1"}), 404, "not_found")

    async def test_a_folder_publishes_each_file_that_changed(self) -> None:
        await self.save(TEST, ONE)
        await self.save(GEO, MESH)
        await self.save(f"{OLI}/below/deep.usda", ONE)
        await self.save(f"{OLI}/.hidden.usda", ONE)
        first = await self.publish(OLI, note="all of it")
        self.assertEqual([(one["file"], one["revision"]) for one in first["published"]], [(GEO, 1), (TEST, 1)])
        self.assertEqual(first["unchanged"], [])
        # One publish: one id for its revisions, the note on each.
        self.assertEqual(len({one["publish"] for one in first["published"]}), 1)
        self.assertEqual({one["note"] for one in first["published"]}, {"all of it"})
        # Not below it, and not a name with a dot first.
        self.assertEqual((await self.history(f"{OLI}/below/deep.usda"))["revisions"], [])

        await self.save(TEST, TWO)
        second = await self.publish(OLI)
        self.assertEqual([(one["file"], one["revision"]) for one in second["published"]], [(TEST, 2)])
        self.assertEqual(second["unchanged"], [GEO])
        self.assertNotEqual(second["published"][0]["publish"], first["published"][0]["publish"])

        # Nothing changed: no revision, and no refusal either.
        self.assertEqual(await self.publish(OLI, status=200), {"published": [], "unchanged": [GEO, TEST]})
        self.assertEqual(await self.publish(TEST, status=200), {"published": [], "unchanged": [TEST]})
        # A new version of the same content, as an S3 tool writes it, is no change.
        await self.write(GEO, MESH)
        await self.deliver()
        self.assertEqual((await self.publish(GEO, status=200))["unchanged"], [GEO])
        self.assertEqual([one["revision"] for one in (await self.history(TEST))["revisions"]], [2, 1])

    async def test_a_folder_publishes_the_files_named(self) -> None:
        await self.save(TEST, ONE)
        await self.save(GEO, MESH)
        await self.save(f"{OLI}/other.usda", ONE)
        done = await self.publish(OLI, files=["test.usda", "geo.usdc"])
        self.assertEqual([one["file"] for one in done["published"]], [GEO, TEST])
        self.assertEqual((await self.history(f"{OLI}/other.usda"))["revisions"], [])
        # Named, and unchanged: said so.
        await self.save(TEST, TWO)
        done = await self.publish(OLI, files=["test.usda", "geo.usdc"])
        self.assertEqual(([one["file"] for one in done["published"]], done["unchanged"]), ([TEST], [GEO]))

        async def refused(files: list[str], status: int, code: str, path: str = OLI) -> None:
            self.refused(await self.wim.post(f"{SHOW}/revisions/{path}", json={"files": files}), status, code)

        await refused(["nothing.usda"], 404, "not_found")
        await refused(["below/deep.usda"], 400, "bad_path")
        await refused([".hidden"], 400, "bad_path")
        await refused(["test.usda@1"], 400, "bad_path")
        await refused([], 400, "bad_request")
        await refused(["test.usda", "test.usda"], 400, "bad_request")
        await refused(["test.usda"], 400, "bad_request", path=TEST)
        await self.save(f"{OLI}/below/deep.usda", ONE)
        await refused(["below"], 400, "not_a_file")
        # Nothing was published by any of them.
        self.assertEqual([one["revision"] for one in (await self.history(TEST))["revisions"]], [2, 1])

    async def test_labels_are_a_files_own(self) -> None:
        await self.save(TEST, ONE)
        await self.save(GEO, MESH)
        await self.publish(OLI)
        await self.save(TEST, TWO)
        await self.publish(TEST)
        # Only those with the right `labels`.
        self.refused(await self.wim.put(f"{SHOW}/labels/approved/{TEST}", json={"revision": 1}), 403, "not_allowed")
        answered = await self.lea.put(f"{SHOW}/labels/approved/{TEST}", json={"revision": 1})
        self.assertEqual(answered.status_code, 200, answered.text)
        said = answered.json()
        self.assertEqual((said["file"], said["label"], said["revision"], said["by"]), (TEST, "approved", 1, "lea"))
        await self.deliver()
        self.assertEqual((await self.history(TEST))["labels"], {"approved": [1]})
        # Another file's labels are its own.
        self.assertEqual((await self.history(GEO))["labels"], {})
        self.refused(await self.api.get(f"{SHOW}/files/{GEO}@approved"), 404, "no_revision")

        # A label moves.
        await self.lea.put(f"{SHOW}/labels/approved/{TEST}", json={"revision": 2})
        await self.deliver()
        self.assertEqual((await self.head(f"{TEST}@approved")).headers["x-usdcc-revision"], "2")
        history = await self.history(TEST)
        self.assertEqual(history["labels"], {"approved": [2]})
        self.assertEqual([revision["labels"] for revision in history["revisions"]], [["approved"], []])

        self.refused(await self.lea.put(f"{SHOW}/labels/approved/{TEST}", json={"revision": 7}), 404, "no_revision")
        self.refused(await self.lea.put(f"{SHOW}/labels/Approved!/{TEST}", json={"revision": 1}), 400, "bad_label")
        self.refused(await self.lea.put(f"{SHOW}/labels/approved/{TEST}@1", json={"revision": 1}), 400, "pinned")
        self.refused(await self.lea.put(f"{SHOW}/labels/approved/{OLI}", json={"revision": 1}), 404, "no_revision")
        self.assertEqual((await self.lea.delete(f"{SHOW}/labels/approved/{TEST}")).status_code, 204)
        await self.deliver()
        self.refused(await self.lea.delete(f"{SHOW}/labels/approved/{TEST}"), 404, "not_found")
        self.refused(await self.lea.delete(f"{SHOW}/labels/approved/{GEO}"), 404, "not_found")
        self.refused(await self.api.get(f"{SHOW}/files/{TEST}@approved"), 404, "no_revision")

    async def test_the_history_of_a_file(self) -> None:
        await self.save(TEST, ONE)
        # Never published: none.
        self.assertEqual(await self.history(TEST), {"file": TEST, "revisions": [], "labels": {}})
        await self.publish(note="one")
        await self.save(TEST, TWO)
        await self.publish(note="two")
        history = await self.history(TEST)
        self.assertEqual(history["file"], TEST)
        self.assertEqual(
            [(one["revision"], one["note"], one["by"]) for one in history["revisions"]],
            [(2, "two", "wim"), (1, "one", "wim")],
        )
        self.assertEqual(sorted(history["revisions"][0]), ["by", "labels", "note", "publish", "revision", "time"])
        # A pinned path is the same file's.
        self.assertEqual(await self.history(f"{TEST}@1"), history)
        # Nothing at all, and a folder, which has none.
        self.refused(await self.api.get(f"{SHOW}/revisions/{OLI}/nothing.usda"), 404, "not_found")
        self.refused(await self.api.get(f"{SHOW}/revisions/{OLI}"), 400, "not_a_file")

    async def test_a_pinned_path_is_never_written(self) -> None:
        await self.save(TEST, ONE)
        await self.publish()
        for pinned in (f"{TEST}@1", f"{TEST}@9", f"{TEST}@approved"):
            answered = await self.wim.post(
                f"{SHOW}/uploads",
                json={"files": [{"path": pinned, "size": 3, "sha256": sha256(b"new"), "base": "any"}]},
            )
            self.refused(answered, 400, "pinned")
            self.refused(await self.wim.delete(f"{SHOW}/files/{pinned}"), 400, "pinned")
            self.refused(
                await self.wim.post(f"{SHOW}/move", json={"from": pinned, "to": f"{OLI}/x.usda"}), 400, "pinned"
            )
            self.refused(await self.wim.post(f"{SHOW}/move", json={"from": TEST, "to": pinned}), 400, "pinned")
            self.refused(await self.wim.post(f"{SHOW}/revisions/{pinned}", json={}), 400, "pinned")
        self.assertEqual(await self.read(TEST), ONE)

    async def test_what_cant_be_published(self) -> None:
        await self.save(TEST, ONE)
        # Not by a reader.
        self.refused(await self.api.post(f"{SHOW}/revisions/{TEST}", json={}), 403, "not_allowed")
        self.refused(await self.wim.post(f"{SHOW}/revisions/{OLI}/nothing.usda", json={}), 404, "not_found")
        self.refused(await self.wim.post(f"{SHOW}/revisions/{OLI}/.asset_info/x.json", json={}), 400, "bad_path")
        await self.save(f"{OLI}/only/below/deep.usda", ONE)
        self.refused(await self.wim.post(f"{SHOW}/revisions/{OLI}/only", json={}), 400, "empty")

    async def test_a_loose_file_in_the_library_is_published(self) -> None:
        await self.save("loose.usda", ONE)
        (made,) = (await self.publish("loose.usda"))["published"]
        self.assertEqual((made["file"], made["revision"]), ("loose.usda", 1))
        self.assertIsNotNone(await self.content(".asset_info/revisions/loose.usda/1.json"))
        await self.save("loose.usda", TWO)
        self.assertEqual(await self.read("loose.usda@1"), ONE)
        self.assertEqual([one["revision"] for one in (await self.history("loose.usda@1"))["revisions"]], [1])

    async def test_two_publish_at_once_and_each_gets_a_number(self) -> None:
        await self.save(TEST, ONE)
        answers = await asyncio.gather(
            *(self.wim.post(f"{SHOW}/revisions/{TEST}", json={"note": str(n)}) for n in range(3))
        )
        # One that starts after another's revision is written finds the file unchanged; the rest
        # each get a number of their own, with none taken twice and none left out.
        made = [answered.json()["published"][0]["revision"] for answered in answers if answered.status_code == 201]
        for answered in answers:
            self.assertIn(answered.status_code, (200, 201), answered.text)
            if answered.status_code == 200:
                self.assertEqual(answered.json(), {"published": [], "unchanged": [TEST]})
        self.assertTrue(made, "the first makes revision 1")
        self.assertEqual(sorted(made), list(range(1, len(made) + 1)))
        history = await self.history(TEST)
        self.assertEqual(sorted(one["revision"] for one in history["revisions"]), sorted(made))

    async def test_a_move_takes_the_revisions_along(self) -> None:
        await self.save(TEST, ONE)
        await self.publish()
        await self.lea.put(f"{SHOW}/labels/approved/{TEST}", json={"revision": 1})
        await self.save(TEST, TWO)
        await self.publish()
        await self.save(TEST, THREE)
        await self.deliver()
        self.assertEqual(await self.read(f"{TEST}@1"), ONE)

        moved = await self.wim.post(f"{SHOW}/move", json={"from": TEST, "to": "sets/renamed.usda"})
        self.assertEqual(moved.status_code, 200, moved.text)
        self.assertEqual(moved.json()["state"], "done")
        await self.deliver()
        # Its revisions, labels and all, found under its new name; the old name has nothing.
        history = await self.history("sets/renamed.usda")
        self.assertEqual(
            ([one["revision"] for one in history["revisions"]], history["labels"]), ([2, 1], {"approved": [1]})
        )
        self.assertEqual(await self.read("sets/renamed.usda@1"), ONE)
        self.assertEqual(await self.read("sets/renamed.usda@approved"), ONE)
        self.assertEqual(await self.read("sets/renamed.usda@2"), TWO)
        self.assertEqual(await self.read("sets/renamed.usda"), THREE)
        self.assertIsNone(await self.content(f"{OLI}/.asset_info/revisions/test.usda/1.json"))
        self.refused(await self.api.get(f"{SHOW}/revisions/{TEST}"), 404, "not_found")
        self.refused(await self.api.get(f"{SHOW}/files/{TEST}@1"), 404, "no_revision")
        # And go on from there.
        self.assertEqual((await self.publish("sets/renamed.usda"))["published"][0]["revision"], 3)

        # Not over another file's revisions: a file of that name, published and deleted, left them.
        await self.save(TEST, ONE)
        await self.publish()
        self.assertEqual((await self.wim.delete(f"{SHOW}/files/{TEST}")).status_code, 200)
        await self.deliver()
        self.refused(await self.wim.post(f"{SHOW}/move", json={"from": "sets/renamed.usda", "to": TEST}), 409, "exists")
        self.assertEqual(await self.read("sets/renamed.usda"), THREE)

        # A folder's move takes its .asset_info, and so its files' revisions.
        moved = await self.wim.post(f"{SHOW}/move", json={"from": "sets", "to": "shots/sets"})
        self.assertEqual(moved.status_code, 202, moved.text)
        await self.app.state.moves.wait(self.app.state.moves.get(moved.json()["id"]))
        await self.deliver()
        self.assertEqual(await self.read("shots/sets/renamed.usda@1"), ONE)
        self.assertEqual(len((await self.history("shots/sets/renamed.usda"))["revisions"]), 3)

    async def test_a_delete_keeps_the_revisions(self) -> None:
        await self.save(TEST, ONE)
        await self.publish()
        await self.save(TEST, TWO)
        await self.publish()
        self.assertEqual((await self.wim.delete(f"{SHOW}/files/{TEST}")).status_code, 200)
        await self.deliver()
        self.refused(await self.api.get(f"{SHOW}/files/{TEST}"), 404, "not_found")
        # What was published is still there to read.
        self.assertEqual(await self.read(f"{TEST}@1"), ONE)
        self.assertEqual(await self.read(f"{TEST}@2"), TWO)
        self.assertEqual((await self.head(f"{TEST}@2")).headers["x-usdcc-sha256"], sha256(TWO))
        self.assertEqual([one["revision"] for one in (await self.history(TEST))["revisions"]], [2, 1])
        # Nothing to publish while it's gone; then it goes on from the last number.
        self.refused(await self.wim.post(f"{SHOW}/revisions/{TEST}", json={}), 404, "not_found")
        await self.save(TEST, THREE)
        self.assertEqual((await self.publish())["published"][0]["revision"], 3)

    async def test_an_at_that_pins_nothing_is_part_of_a_name(self) -> None:
        folder = "oli@3"
        await self.save(f"{folder}/x.usda", ONE)
        await self.save("me@studio.txt", TWO)
        self.assertEqual(await self.names(folder), ["x.usda"])
        self.assertEqual(await self.read(f"{folder}/x.usda"), ONE)
        self.assertEqual(await self.read("me@studio.txt"), TWO)
        self.assertEqual((await self.head(folder)).headers["x-usdcc-kind"], "folder")
        # Published as any other, and pinned on the file's own name.
        self.assertEqual((await self.publish(f"{folder}/x.usda"))["published"][0]["file"], f"{folder}/x.usda")
        self.assertEqual(await self.read(f"{folder}/x.usda@1"), ONE)
        self.assertEqual((await self.publish(folder, status=200))["unchanged"], [f"{folder}/x.usda"])
        self.assertEqual((await self.publish("me@studio.txt"))["published"][0]["file"], "me@studio.txt")
        self.assertEqual(await self.read("me@studio.txt@1"), TWO)
        # Written, removed and moved as any other.
        await self.save(f"{folder}/y.usda", TWO)
        moved = await self.wim.post(f"{SHOW}/move", json={"from": "me@studio.txt", "to": f"{folder}/me@studio.txt"})
        self.assertEqual(moved.status_code, 200, moved.text)
        await self.deliver()
        self.assertEqual(await self.read(f"{folder}/me@studio.txt@1"), TWO)
        self.assertEqual((await self.wim.delete(f"{SHOW}/files/{folder}/y.usda")).status_code, 200)


if __name__ == "__main__":
    unittest.main()
