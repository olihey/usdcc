"""Labels: the list a library has, unique and shared ones on a file's revisions, and the labels
in a folder's listing (docs/done/REVISION_LABELS.md §3)."""

from __future__ import annotations

import json
import sys
import unittest
from datetime import timedelta
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))

from api_server import SHOW
from test_api_revisions import GEO, MESH, OLI, ONE, TEST, THREE, TWO, Publisher

from usdcc_assetserver.index.sqlite import SqliteIndex
from usdcc_assetserver.labels import LIST_KEY, labelled_file, labels_key

LABELS = f"{SHOW}/labels"
# What a show might have: anyone who saves asks for a review, a lead approves.
SHOWS = [
    {"name": "review", "description": "Ready for the lead to look at", "needs": "write"},
    {"name": "approved", "unique": True, "color": "green"},
    {"name": "client", "retired": True},
]


class Keys(unittest.TestCase):
    def test_a_files_labels_are_beside_its_revisions(self) -> None:
        for file in ("oli/test.usda", "loose.usda", "a/b/c d.usd", "oli/.asset_info.usda"):
            self.assertEqual(labelled_file(labels_key(file)), file)
        for other in (
            LIST_KEY,
            "oli/labels.json",
            "oli/.asset_info/revisions/test.usda/3.json",
            "oli/.asset_info/revisions/labels.json",
            "oli/.asset_info/revisions/a/b/labels.json",
        ):
            self.assertIsNone(labelled_file(other), other)


class Labelled(Publisher):
    """The server of the revisions' tests, and root, who runs "show"."""

    def setUp(self) -> None:
        super().setUp()
        self.root = self.a_client(self.users.add("root", "show", ["admin"]))

    async def asyncTearDown(self) -> None:
        await self.root.aclose()
        await super().asyncTearDown()

    async def set_list(self, labels: list[dict] = SHOWS, etag: str | None = None) -> dict:
        if etag is None:
            etag = (await self.api.get(LABELS)).json()["etag"]
        answered = await self.root.put(LABELS, json={"labels": labels}, headers={"If-Match": etag} if etag else {})
        self.assertEqual(answered.status_code, 200, answered.text)
        await self.deliver()
        return answered.json()

    async def three_revisions(self) -> None:
        for content in (ONE, TWO, THREE):
            await self.save(TEST, content)
            await self.publish()

    async def put(self, label: str, revision: int, file: str = TEST, by=None) -> dict:
        answered = await (by or self.lea).put(f"{LABELS}/{label}/{file}", json={"revision": revision})
        self.assertEqual(answered.status_code, 200, answered.text)
        await self.deliver()
        return answered.json()

    async def reads(self, label: str, file: str = TEST) -> str:
        return (await self.head(f"{file}@{label}")).headers.get("x-usdcc-revision", "")

    async def entries(self, folder: str = OLI, **query: object) -> dict[str, dict]:
        answered = await self.api.get(f"{SHOW}/tree/{folder}", params=query)
        self.assertEqual(answered.status_code, 200, answered.text)
        return {entry["name"]: entry for entry in answered.json()["entries"]}


class TheList(Labelled):
    async def test_a_library_without_one_has_approved(self) -> None:
        self.assertIn("labels", (await self.api.get("/api/v1")).json()["can"])
        answered = await self.api.get(LABELS)
        self.assertEqual(answered.status_code, 200, answered.text)
        self.assertNotIn("etag", answered.headers)
        self.assertEqual(
            answered.json(),
            {
                "labels": [
                    {
                        "name": "approved",
                        "description": "",
                        "unique": True,
                        "needs": "labels",
                        "color": "",
                        "retired": False,
                    }
                ],
                "etag": "",
                "listed": False,
            },
        )
        # Not for one who can't read the library, and not of a library there isn't.
        self.refused(await self.api.get("/api/v1/libraries/other/labels"), 403, "not_allowed")
        self.refused(await self.api.get("/api/v1/libraries/nothing/labels"), 404, "no_library")

    async def test_an_admin_sets_it_and_only_on_what_was_read(self) -> None:
        for client in (self.api, self.wim, self.lea):
            self.refused(await client.put(LABELS, json={"labels": SHOWS}), 403, "not_allowed")
        said = await self.set_list()
        self.assertEqual([kind["name"] for kind in said["labels"]], ["review", "approved", "client"])
        self.assertEqual((said["listed"], bool(said["etag"])), (True, True))
        # In the store, with the library.
        stored = json.loads(await self.content(LIST_KEY))
        self.assertEqual((stored["format"], stored["version"]), ("usdcc-label-list", 1))
        self.assertEqual(
            stored["labels"],
            [
                {"name": "review", "description": "Ready for the lead to look at", "needs": "write"},
                {"name": "approved", "unique": True, "needs": "labels", "color": "green"},
                {"name": "client", "needs": "labels", "retired": True},
            ],
        )
        read = await self.api.get(LABELS)
        self.assertEqual((read.headers["etag"], read.json()), (said["etag"], said))

        # Without the ETag it was read at, or with an old one, nothing is written.
        self.refused(await self.root.put(LABELS, json={"labels": []}), 412, "changed")
        again = await self.set_list([*SHOWS, {"name": "final"}])
        self.refused(
            await self.root.put(LABELS, json={"labels": []}, headers={"If-Match": said["etag"]}), 412, "changed"
        )
        self.assertEqual(len((await self.api.get(LABELS)).json()["labels"]), 4)
        self.assertNotEqual(again["etag"], said["etag"])

    async def test_what_cant_be_a_list(self) -> None:
        async def refused(labels: list[dict], status: int, code: str) -> None:
            self.refused(await self.root.put(LABELS, json={"labels": labels}), status, code)

        await refused([{"name": "Approved"}], 400, "bad_label")
        await refused([{"name": "3d"}], 400, "bad_label")
        await refused([{"name": "newest"}], 400, "bad_label")
        await refused([{"name": "latest"}], 400, "bad_label")
        await refused([{"name": "review"}, {"name": "review"}], 400, "bad_label")
        await refused([{"name": "review", "color": "#4caf50"}], 400, "bad_color")
        await refused([{"name": "review", "color": "pink"}], 400, "bad_color")
        await refused([{"name": "review", "needs": "read"}], 400, "bad_request")
        await refused([{"name": "review", "description": "x" * 201}], 400, "bad_request")
        await refused([{"name": f"label{n}"} for n in range(101)], 400, "too_many")
        self.assertIsNone(await self.content(LIST_KEY))

    async def test_a_label_in_use_stays_and_one_on_two_revisions_stays_shared(self) -> None:
        await self.three_revisions()
        await self.set_list()
        await self.put("review", 1, by=self.wim)
        await self.put("review", 2, by=self.wim)
        await self.put("approved", 1)
        etag = (await self.api.get(LABELS)).json()["etag"]

        async def refused(labels: list[dict], code: str) -> str:
            return self.refused(
                await self.root.put(LABELS, json={"labels": labels}, headers={"If-Match": etag}), 409, code
            )

        # On a revision: it can be retired, and not taken out.
        self.assertIn("retire", await refused([SHOWS[1], SHOWS[2]], "in_use"))
        # On two revisions of a file: not made unique.
        self.assertIn(TEST, await refused([{"name": "review", "unique": True}, SHOWS[1], SHOWS[2]], "not_unique"))
        # Off one of them, it can be. And a unique one can always be shared.
        self.assertEqual((await self.wim.delete(f"{LABELS}/review/{TEST}", params={"revision": 1})).status_code, 204)
        await self.deliver()
        await self.set_list([{"name": "review", "unique": True}, {"name": "approved"}, SHOWS[2]])
        # One that nothing has goes.
        await self.set_list([{"name": "review"}, {"name": "approved"}])

    async def test_a_list_changed_around_the_server_is_read_again(self) -> None:
        await self.three_revisions()
        self.refused(await self.lea.put(f"{LABELS}/final/{TEST}", json={"revision": 1}), 400, "unknown_label")
        listed = {"format": "usdcc-label-list", "version": 1, "labels": [{"name": "final"}, {"name": "Not One"}, 7]}
        await self.write(LIST_KEY, json.dumps(listed).encode())
        await self.deliver()
        await self.put("final", 1)
        # What can't be a label isn't on it; `approved` isn't either, as the list doesn't have it.
        self.assertEqual([kind["name"] for kind in (await self.api.get(LABELS)).json()["labels"]], ["final"])
        self.refused(await self.lea.put(f"{LABELS}/approved/{TEST}", json={"revision": 1}), 400, "unknown_label")
        # With no event of it, a scan tells.
        await self.write(LIST_KEY, json.dumps({**listed, "labels": [{"name": "final", "retired": True}]}).encode())
        self.posts.clear()
        self.now += timedelta(minutes=1)
        await self.libraries.scan("show")
        self.refused(await self.lea.put(f"{LABELS}/final/{TEST}", json={"revision": 2}), 409, "retired")
        # Something else under that name: no labels, until an admin writes a list over it.
        await self.write(LIST_KEY, b"not a list")
        await self.deliver()
        self.assertEqual((await self.api.get(LABELS)).json()["labels"], [])
        await self.set_list()


class OnRevisions(Labelled):
    async def test_only_a_label_of_the_list_by_one_who_may(self) -> None:
        await self.three_revisions()
        await self.set_list()
        self.refused(await self.lea.put(f"{LABELS}/final/{TEST}", json={"revision": 1}), 400, "unknown_label")
        self.refused(await self.lea.put(f"{LABELS}/client/{TEST}", json={"revision": 1}), 409, "retired")
        self.refused(await self.lea.put(f"{LABELS}/newest/{TEST}", json={"revision": 1}), 400, "bad_label")
        # `review` needs `write`, `approved` needs `labels`: anna has neither, wim the first, lea both.
        self.refused(await self.api.put(f"{LABELS}/review/{TEST}", json={"revision": 1}), 403, "not_allowed")
        self.refused(await self.wim.put(f"{LABELS}/approved/{TEST}", json={"revision": 1}), 403, "not_allowed")
        await self.put("review", 1, by=self.wim)
        await self.put("approved", 1)
        self.refused(await self.api.delete(f"{LABELS}/review/{TEST}"), 403, "not_allowed")
        self.refused(await self.wim.delete(f"{LABELS}/approved/{TEST}"), 403, "not_allowed")
        # One that needs `admin`.
        await self.set_list([*SHOWS, {"name": "final", "needs": "admin"}])
        self.refused(await self.lea.put(f"{LABELS}/final/{TEST}", json={"revision": 1}), 403, "not_allowed")
        self.assertEqual((await self.put("final", 3, by=self.root))["by"], "root")

    async def test_a_unique_label_moves_and_says_from_where(self) -> None:
        await self.three_revisions()
        first = await self.put("approved", 1)
        self.assertEqual((first["revision"], first["by"]), (1, "lea"))
        self.assertNotIn("moved_from", first)
        moved = await self.put("approved", 3)
        self.assertEqual((moved["revision"], moved["moved_from"]), (3, 1))
        self.assertEqual((await self.history(TEST))["labels"], {"approved": [3]})
        self.assertEqual(await self.reads("approved"), "3")
        # On it already: nothing is written, and who put it there stays.
        before = await self.content(labels_key(TEST))
        self.now += timedelta(minutes=5)
        again = await self.put("approved", 3, by=self.root)
        self.assertEqual((again["by"], again["time"]), ("lea", moved["time"]))
        self.assertNotIn("moved_from", again)
        self.assertEqual(await self.content(labels_key(TEST)), before)

    async def test_a_shared_label_is_on_several_and_reads_the_newest(self) -> None:
        await self.three_revisions()
        await self.set_list()
        await self.put("review", 2, by=self.wim)
        second = await self.put("review", 1, by=self.wim)
        self.assertNotIn("moved_from", second)
        history = await self.history(TEST)
        self.assertEqual(history["labels"], {"review": [2, 1]})
        self.assertEqual([one["labels"] for one in history["revisions"]], [[], ["review"], ["review"]])
        self.assertEqual(await self.reads("review"), "2")
        self.assertEqual(await self.read(f"{TEST}@review"), TWO)
        await self.put("review", 3, by=self.wim)
        self.assertEqual(await self.reads("review"), "3")

        # Taken off the newest, it reads the one before; off one it isn't on is nothing.
        async def take_off(**query: int) -> int:
            answered = await self.wim.delete(f"{LABELS}/review/{TEST}", params=query)
            await self.deliver()
            return answered.status_code

        self.assertEqual(await take_off(revision=3), 204)
        self.assertEqual(await self.reads("review"), "2")
        self.assertEqual(await take_off(revision=3), 404)
        self.assertEqual((await self.history(TEST))["labels"], {"review": [2, 1]})
        # Off every revision at once.
        self.assertEqual(await take_off(), 204)
        self.assertEqual((await self.history(TEST))["labels"], {})
        self.refused(await self.api.get(f"{SHOW}/files/{TEST}@review"), 404, "no_revision")
        self.assertEqual(await take_off(), 404)

    async def test_every_change_says_who_made_it(self) -> None:
        await self.three_revisions()
        await self.set_list()
        await self.put("review", 1, by=self.wim)
        self.now += timedelta(minutes=5)
        await self.put("approved", 1)
        stored = json.loads(await self.content(labels_key(TEST)))
        self.assertEqual((stored["format"], stored["version"]), ("usdcc-labels", 2))
        self.assertEqual(stored["changed"], {"by": "lea", "time": "2026-12-11T10:20:00.000Z"})
        self.assertEqual(
            stored["labels"],
            {
                "approved": [{"revision": 1, "by": "lea", "time": "2026-12-11T10:20:00.000Z"}],
                "review": [{"revision": 1, "by": "wim", "time": "2026-12-11T10:15:00.000Z"}],
            },
        )
        # The last label taken off leaves the file, with none: a marker would say when, and not who.
        self.now += timedelta(minutes=5)
        self.assertEqual((await self.lea.delete(f"{LABELS}/approved/{TEST}")).status_code, 204)
        self.assertEqual((await self.root.delete(f"{LABELS}/review/{TEST}")).status_code, 204)
        stored = json.loads(await self.content(labels_key(TEST)))
        self.assertEqual((stored["changed"]["by"], stored["labels"]), ("root", {}))
        # The store has every version of it, each with whose it is.
        versions = await self.store.versions("show", labels_key(TEST))
        who = []
        for version in versions:
            data, _ = await self.store.get_small("show", labels_key(TEST), version=version.version)
            who.append(json.loads(data)["changed"]["by"])
        self.assertEqual(sorted(who), ["lea", "lea", "root", "wim"])

    async def test_labels_from_before_there_was_a_list(self) -> None:
        await self.three_revisions()
        # As the server before wrote them: one revision for a label, and any name.
        old = {
            "format": "usdcc-labels",
            "version": 1,
            "labels": {
                "approved": {"revision": 1, "by": "lea", "time": "2026-12-01T09:00:00.000Z"},
                "typed": {"revision": 2, "by": "lea", "time": "2026-12-01T09:00:00.000Z"},
            },
        }
        await self.write(labels_key(TEST), json.dumps(old).encode())
        await self.deliver()
        self.assertEqual((await self.history(TEST))["labels"], {"approved": [1], "typed": [2]})
        self.assertEqual((await self.reads("approved"), await self.reads("typed")), ("1", "2"))
        self.assertEqual((await self.entries())["test.usda"]["labels"], {"approved": 1, "typed": 2})
        # One that isn't on the list is as a retired one: read, and taken off, not put on.
        self.refused(await self.lea.put(f"{LABELS}/typed/{TEST}", json={"revision": 3}), 400, "unknown_label")
        self.refused(await self.wim.delete(f"{LABELS}/typed/{TEST}"), 403, "not_allowed")
        # The next change writes it as it's written now.
        self.assertEqual((await self.put("approved", 3))["moved_from"], 1)
        stored = json.loads(await self.content(labels_key(TEST)))
        self.assertEqual((stored["version"], stored["changed"]["by"]), (2, "lea"))
        self.assertEqual([one["revision"] for one in stored["labels"]["typed"]], [2])
        self.assertEqual((await self.lea.delete(f"{LABELS}/typed/{TEST}")).status_code, 204)


class Listings(Labelled):
    async def asyncSetUp(self) -> None:
        await super().asyncSetUp()
        await self.three_revisions()
        await self.save(GEO, MESH)
        await self.save(f"{OLI}/plain.usda", ONE)
        await self.save(f"{OLI}/below/deep.usda", ONE)
        await self.publish(OLI, files=["geo.usdc"])
        await self.publish(f"{OLI}/below/deep.usda")
        await self.set_list()

    async def test_a_folders_files_have_their_labels(self) -> None:
        await self.put("approved", 2)
        await self.put("review", 3, by=self.wim)
        await self.put("review", 1, by=self.wim)
        await self.put("review", 1, GEO, by=self.wim)
        entries = await self.entries()
        self.assertEqual(sorted(entries), ["below", "geo.usdc", "plain.usda", "test.usda"])
        # Each label with the newest revision that has it, in the list's order.
        self.assertEqual(list(entries["test.usda"]["labels"].items()), [("review", 3), ("approved", 2)])
        self.assertEqual(entries["geo.usdc"]["labels"], {"review": 1})
        self.assertNotIn("labels", entries["plain.usda"])
        self.assertNotIn("labels", entries["below"])
        # At once, before the store has told of the write.
        answered = await self.lea.put(f"{LABELS}/approved/{GEO}", json={"revision": 1})
        self.assertEqual(answered.status_code, 200, answered.text)
        self.assertEqual((await self.entries())["geo.usdc"]["labels"], {"review": 1, "approved": 1})
        await self.deliver()
        self.assertEqual((await self.entries())["geo.usdc"]["labels"], {"review": 1, "approved": 1})
        # Taken off, they're gone from it.
        self.assertEqual((await self.wim.delete(f"{LABELS}/review/{TEST}")).status_code, 204)
        self.assertEqual((await self.entries())["test.usda"]["labels"], {"approved": 2})

    async def test_a_folder_filtered_by_a_label(self) -> None:
        await self.put("approved", 2)
        await self.put("review", 1, GEO, by=self.wim)
        await self.put("approved", 1, f"{OLI}/below/deep.usda")
        # The files with it, and every folder, to go on from.
        self.assertEqual(await self.names(OLI, label="approved"), ["below/", "test.usda"])
        self.assertEqual(await self.names(OLI, label="review"), ["below/", "geo.usdc"])
        self.assertEqual(await self.names(OLI, label="client"), ["below/"])
        self.assertEqual(await self.names(f"{OLI}/below", label="approved"), ["deep.usda"])
        self.assertEqual(await self.names(OLI), ["below/", "geo.usdc", "plain.usda", "test.usda"])
        self.refused(await self.api.get(f"{SHOW}/tree/{OLI}", params={"label": "Not One"}), 400, "bad_label")

    async def test_a_filtered_folder_in_pages(self) -> None:
        names = [f"file{n:02}.usda" for n in range(12)]
        for name in names:
            await self.save(f"many/{name}", ONE)
        await self.publish("many")
        for name in names[::2]:
            await self.put("approved", 1, f"many/{name}")
        seen: list[str] = []
        after: str | None = ""
        while after is not None:
            query = {"label": "approved", "limit": 4, **({"after": after} if after else {})}
            page = (await self.api.get(f"{SHOW}/tree/many", params=query)).json()
            self.assertLessEqual(len(page["entries"]), 4)
            seen += [entry["name"] for entry in page["entries"]]
            after = page.get("next")
        self.assertEqual(seen, names[::2])

    async def test_a_move_and_a_delete(self) -> None:
        await self.put("approved", 2)
        moved = await self.wim.post(f"{SHOW}/move", json={"from": TEST, "to": "sets/renamed.usda"})
        self.assertEqual(moved.json()["state"], "done")
        await self.deliver()
        self.assertEqual((await self.entries("sets"))["renamed.usda"]["labels"], {"approved": 2})
        self.assertEqual(await self.names("sets", label="approved"), ["renamed.usda"])
        self.assertEqual(await self.names(OLI, label="approved"), ["below/"])
        # A deleted file isn't listed, whatever its revisions have; the label is still in use.
        self.assertEqual((await self.wim.delete(f"{SHOW}/files/sets/renamed.usda")).status_code, 200)
        await self.deliver()
        self.assertEqual(await self.names("sets", label="approved"), [])
        etag = (await self.api.get(LABELS)).json()["etag"]
        self.refused(
            await self.root.put(LABELS, json={"labels": [SHOWS[0]]}, headers={"If-Match": etag}), 409, "in_use"
        )

    async def test_labels_written_around_the_server(self) -> None:
        await self.put("approved", 1)
        around = {
            "format": "usdcc-labels",
            "version": 2,
            "labels": {"review": [{"revision": 3, "by": "an S3 tool", "time": ""}, {"revision": 2}]},
        }
        # Told by the store.
        await self.write(labels_key(TEST), json.dumps(around).encode())
        await self.deliver()
        self.assertEqual((await self.entries())["test.usda"]["labels"], {"review": 3})
        self.assertEqual(await self.reads("review"), "3")
        # Not told: a scan finds it. One that's gone takes the labels along.
        await self.write(labels_key(GEO), json.dumps(around).encode())
        await self.store.delete("show", labels_key(TEST))
        self.posts.clear()
        self.assertNotIn("labels", (await self.entries())["geo.usdc"])
        self.now += timedelta(minutes=1)
        await self.libraries.scan("show")
        entries = await self.entries()
        self.assertEqual(entries["geo.usdc"]["labels"], {"review": 3})
        self.assertNotIn("labels", entries["test.usda"])
        # Something else under that name is no labels, and no failure of the scan.
        await self.write(labels_key(GEO), b"not labels")
        self.posts.clear()
        self.now += timedelta(minutes=1)
        await self.libraries.scan("show")
        self.assertNotIn("labels", (await self.entries())["geo.usdc"])

    async def test_the_index_deleted_has_the_labels_again(self) -> None:
        await self.put("approved", 2)
        await self.put("review", 1, by=self.wim)
        await self.put("review", 3, by=self.wim)
        again = SqliteIndex(":memory:")
        self.addCleanup(again.close)
        await self.some_libraries(again).start()
        self.assertEqual(again.labels_in("show", OLI, "", "~"), self.index.labels_in("show", OLI, "", "~"))
        self.assertEqual(again.labels_in("show", OLI, "", "~"), {"test.usda": {"approved": 2, "review": 3}})
        self.assertEqual(again.stale_labels("show"), [])
        self.assertEqual((again.label_used("show", "review"), again.label_used("show", "client")), (True, False))
        self.assertEqual((again.label_shared("show", "review"), again.label_shared("show", "approved")), (TEST, ""))


if __name__ == "__main__":
    unittest.main()
