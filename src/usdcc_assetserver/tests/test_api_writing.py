"""The API's writing calls, on the S3 store in memory: uploads, a delete, a move
(docs/in-progress/ASSET_SERVER_IMPLEMENTATION.md §6.1)."""

from __future__ import annotations

import asyncio
import sys
import unittest
from datetime import timedelta
from pathlib import Path
from unittest import mock
from urllib.parse import parse_qs, urlsplit

import httpx

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))

from api_server import KEYS, SHOW, Server, md5_etag, sha256

from usdcc_assetserver import moves
from usdcc_assetserver.store import MAX_UPLOAD_BYTES, StoreError, sha256_to_header

KEY = "Props/My Crate/a+b (1) Größe.usd"
ONE = b"#usda 1.0\n(the crate)\n"
TWO = b"#usda 1.0\n(the crate, with a lid)\n"


class Writer(Server):
    """The server of the reading tests, and wim, who may write to "show" too."""

    def setUp(self) -> None:
        super().setUp()
        self.wim_token = self.users.add("wim", "show", ["read", "write"])
        self.wim = self.a_client(self.wim_token)

    async def asyncTearDown(self) -> None:
        await self.wim.aclose()
        await super().asyncTearDown()

    async def ask(self, *files: dict) -> list[dict]:
        answered = await self.wim.post(f"{SHOW}/uploads", json={"files": list(files)})
        self.assertEqual(answered.status_code, 200, answered.text)
        self.assertEqual(answered.json()["expires"], 300)
        return answered.json()["files"]

    async def ask_one(self, path: str, data: bytes, base: str = "any") -> dict:
        (upload,) = await self.ask({"path": path, "size": len(data), "sha256": sha256(data), "base": base})
        return upload

    async def send(self, upload: dict, data: bytes, **changed: str | None) -> httpx.Response:
        """The bytes to the store as an artist's machine sends them: the URL, its headers, no login."""
        headers = {**upload["headers"], **{name: value for name, value in changed.items() if value is not None}}
        for name, value in changed.items():
            if value is None:
                del headers[name]
        return await self.plain.put(upload["url"], headers=headers, content=data)

    async def save(self, path: str, data: bytes, base: str = "any") -> str:
        """Asks, sends, and hands the store's event to the server. Answers the new ETag."""
        answered = await self.send(await self.ask_one(path, data, base), data)
        self.assertEqual(answered.status_code, 200, answered.text)
        await self.deliver()
        return answered.headers["etag"]

    async def content(self, path: str) -> bytes | None:
        found = await self.store.get_small("show", path)
        return found[0] if found else None

    async def move(self, source: str, target: str) -> httpx.Response:
        return await self.wim.post(f"{SHOW}/move", json={"from": source, "to": target})


class Uploads(Writer):
    async def test_a_file_is_saved_through_the_store(self) -> None:
        self.assertEqual(
            (await self.wim.get("/api/v1")).json()["can"],
            ["read", "write", "revisions", "labels", "remove", "users", "libraries"],
        )
        upload = await self.ask_one(KEY, ONE, base="none")
        self.assertEqual(sorted(upload), ["headers", "path", "url"])
        url = upload["url"]
        # The store by the address artists reach it at, signed for all that holds the client to it.
        self.assertTrue(url.startswith("https://store.studio.test/show/Props/My%20Crate/"), url)
        signed = parse_qs(urlsplit(url).query)
        self.assertEqual(signed["X-Amz-SignedHeaders"], ["host;if-none-match;x-amz-checksum-sha256;x-amz-meta-by"])
        self.assertEqual(signed["X-Amz-Expires"], ["300"])
        self.assertEqual(
            upload["headers"],
            {"x-amz-checksum-sha256": sha256_to_header(sha256(ONE)), "if-none-match": "*", "x-amz-meta-by": "wim"},
        )
        for secret in (KEYS.secret_key, self.wim_token):
            self.assertNotIn(secret, url)

        # Nothing is there until the bytes are: the server wrote nothing itself.
        self.assertIsNone(await self.content(KEY))
        answered = await self.send(upload, ONE)
        self.assertEqual((answered.status_code, answered.headers["etag"]), (200, md5_etag(ONE)))
        self.assertEqual(await self.content(KEY), ONE)
        stored = await self.store.head("show", KEY)
        self.assertEqual((stored.metadata, stored.sha256), ({"by": "wim"}, sha256(ONE)))

        # The index hears of it from the store, as of a file an S3 tool put there.
        self.assertEqual(await self.names(), [])
        self.assertEqual(await self.deliver(), [1])
        (entry,) = (await self.api.get(f"{SHOW}/tree/Props/My Crate")).json()["entries"]
        self.assertEqual((entry["name"], entry["size"], entry["sha256"]), ("a+b (1) Größe.usd", len(ONE), sha256(ONE)))

    async def test_two_writers_on_one_base_and_one_is_refused(self) -> None:
        opened_at = await self.save(KEY, ONE, base="none")
        mine = await self.ask_one(KEY, TWO, base=opened_at)
        theirs = await self.ask_one(KEY, b"theirs", base=opened_at)
        self.assertEqual(mine["headers"]["if-match"], opened_at)
        self.assertEqual((await self.send(mine, TWO)).status_code, 200)
        # Someone saved in between: the store says so, and keeps what it has.
        self.assertEqual((await self.send(theirs, b"theirs")).status_code, 412)
        self.assertEqual(await self.content(KEY), TWO)
        # A file that must not be there yet, and is.
        self.assertEqual((await self.send(await self.ask_one(KEY, b"new", base="none"), b"new")).status_code, 412)
        # On what's there now, it's taken. An ETag without its quotes is the same ETag.
        again = await self.ask_one(KEY, b"theirs", base=md5_etag(TWO).strip('"'))
        self.assertEqual(again["headers"]["if-match"], md5_etag(TWO))
        self.assertEqual((await self.send(again, b"theirs")).status_code, 200)
        self.assertEqual(len(await self.store.versions("show", KEY)), 3)

    async def test_content_that_isnt_what_was_promised(self) -> None:
        upload = await self.ask_one(KEY, ONE)
        self.assertEqual((await self.send(upload, TWO)).status_code, 400)
        self.assertIsNone(await self.content(KEY))
        self.assertEqual(self.posts, [])

    async def test_a_header_changed_or_left_out_and_a_url_that_ran_out(self) -> None:
        upload = await self.ask_one(KEY, ONE, base="none")
        refused = [
            # The condition dropped, to write over what's there.
            await self.send(upload, ONE, **{"if-none-match": None}),
            # Other content, with its own hash.
            await self.send(upload, TWO, **{"x-amz-checksum-sha256": sha256_to_header(sha256(TWO))}),
            # Someone else's name on it.
            await self.send(upload, ONE, **{"x-amz-meta-by": "anna"}),
        ]
        self.assertEqual([answered.status_code for answered in refused], [403, 403, 403])
        # The user's token is nothing to the store, and a signed URL with a login is refused.
        with_login = await self.send(upload, ONE, Authorization=f"Bearer {self.wim_token}")
        self.assertEqual(with_login.status_code, 400)
        self.assertIsNone(await self.content(KEY))

        self.now += timedelta(seconds=301)
        self.assertEqual((await self.send(upload, ONE)).status_code, 403)
        # Asked for again, it's good again.
        self.assertEqual((await self.send(await self.ask_one(KEY, ONE, base="none"), ONE)).status_code, 200)

    async def test_a_file_thats_there_already_isnt_sent(self) -> None:
        etag = await self.save(KEY, ONE)
        upload = await self.ask_one(KEY, ONE)
        self.assertEqual(upload, {"path": KEY, "exists": True, "etag": etag})
        # Whatever it was based on: the file is what the caller wants it to be.
        self.assertEqual((await self.ask_one(KEY, ONE, base='"an-older-etag"'))["exists"], True)
        # But not for a file that must not be there yet: that's for the store to refuse.
        claimed = await self.ask_one(KEY, ONE, base="none")
        self.assertNotIn("exists", claimed)
        self.assertEqual((await self.send(claimed, ONE)).status_code, 412)
        # Other content is sent.
        self.assertIn("url", await self.ask_one(KEY, TWO))

        # The index is a moment behind: the store has something else by now, so it's sent.
        await self.write(KEY, TWO)
        self.assertIn("url", await self.ask_one(KEY, ONE))
        await self.deliver()
        self.assertEqual((await self.ask_one(KEY, TWO))["exists"], True)

    async def test_several_files_in_one_call(self) -> None:
        uploads = await self.ask(
            {"path": "Props/Crate/Crate.usd", "size": len(ONE), "sha256": sha256(ONE), "base": "none"},
            {"path": "Props/Crate/tex/wood.png", "size": len(TWO), "sha256": sha256(TWO).upper()},
        )
        self.assertEqual([upload["path"] for upload in uploads], ["Props/Crate/Crate.usd", "Props/Crate/tex/wood.png"])
        self.assertNotIn("if-none-match", uploads[1]["headers"])
        for upload, data in zip(uploads, (ONE, TWO), strict=True):
            self.assertEqual((await self.send(upload, data)).status_code, 200)
        self.assertEqual(await self.deliver(), [1, 1])
        self.assertEqual(await self.names("Props/Crate"), ["Crate.usd", "tex/"])

    async def test_who_may_not_write(self) -> None:
        one = {"path": KEY, "size": len(ONE), "sha256": sha256(ONE)}
        await self.save(KEY, ONE)
        # anna may read "show", and no more.
        for answered in (
            await self.api.post(f"{SHOW}/uploads", json={"files": [one]}),
            await self.api.delete(f"{SHOW}/files/{KEY}"),
            await self.api.post(f"{SHOW}/move", json={"from": KEY, "to": "Props/b.usd"}),
        ):
            self.assertIn("'anna' may not write", self.refused(answered, 403, "not_allowed"))
        self.assertEqual(await self.content(KEY), ONE)
        # wim may write to "show", and to nothing else.
        self.refused(await self.wim.post("/api/v1/libraries/other/uploads", json={"files": [one]}), 403, "not_allowed")
        self.refused(await self.wim.post("/api/v1/libraries/nothing/uploads", json={"files": [one]}), 404, "no_library")
        self.refused(await self.nobody.post(f"{SHOW}/uploads", json={"files": [one]}), 401, "no_token")

    async def test_what_isnt_asked_right(self) -> None:
        await self.save("Props/Crate/Crate.usd", ONE)
        good = {"path": "Props/a.usd", "size": 3, "sha256": sha256(b"abc")}

        async def refused(status: int, code: str, *files: dict) -> str:
            return self.refused(await self.wim.post(f"{SHOW}/uploads", json={"files": list(files)}), status, code)

        await refused(400, "bad_request")
        await refused(400, "bad_request", {**good, "sha256": "abc"})
        await refused(400, "bad_request", {**good, "size": -1})
        await refused(400, "bad_request", {**good, "base": '"two\nlines"'})
        await refused(400, "bad_request", {**good, "base": 'W/"weak"'})
        await refused(400, "bad_request", good, good)
        self.assertIn("5,368,709,120", await refused(400, "too_large", {**good, "size": MAX_UPLOAD_BYTES + 1}))
        await refused(400, "bad_path", {**good, "path": ""})
        await refused(400, "bad_path", {**good, "path": "Props/../a.usd"})
        # What the server keeps for itself isn't a client's to write: the list of labels and the revisions.
        self.assertIn("server's own", await refused(400, "bad_path", {**good, "path": ".asset_info/labels.json"}))
        for own in (
            ".asset_info/revisions",
            ".asset_info/revisions/a.usd/1.json",
            "Props/Crate/.asset_info/revisions/Crate.usd/labels.json",
            "Props/Crate/.asset_info/revisions/Crate.usd/tex/x.png",
        ):
            await refused(400, "bad_path", {**good, "path": own})
        # Nor is a file where a folder's `.asset_info` would be.
        self.assertIn("a folder's name", await refused(400, "bad_path", {**good, "path": "Props/.asset_info"}))
        # A file where a folder is, and a folder where a file is.
        self.assertIn("it's a folder", await refused(400, "not_a_file", {**good, "path": "Props/Crate"}))
        said = await refused(400, "not_a_folder", {**good, "path": "Props/Crate/Crate.usd/x.usd"})
        self.assertIn("'Props/Crate/Crate.usd' is a file", said)
        await refused(400, "not_a_folder", good, {**good, "path": "Props/a.usd/b.usd"})
        # Nothing was signed for any of it. A file whose name begins with a dot is a file.
        self.assertIn("url", (await self.ask({**good, "path": "Props/.keep"}))[0])

    async def test_a_folders_asset_info_is_a_clients_to_write(self) -> None:
        await self.save("Props/Crate/Crate.usd", ONE)
        tags, thumbnail = "Props/Crate/.asset_info/assets.json", "Props/Crate/.asset_info/Crate.usd.png"
        opened_at = await self.save(tags, b'{"tags": ["wood"]}', base="none")
        await self.save(thumbnail, b"png", base="none")
        # Two who tag at once: the store takes the first, and the second hears that it changed.
        mine = await self.ask_one(tags, b'{"tags": ["wood", "old"]}', base=opened_at)
        theirs = await self.ask_one(tags, b'{"tags": ["wood", "red"]}', base=opened_at)
        self.assertEqual((await self.send(mine, b'{"tags": ["wood", "old"]}')).status_code, 200)
        self.assertEqual((await self.send(theirs, b'{"tags": ["wood", "red"]}')).status_code, 412)
        await self.deliver()
        self.assertEqual(await self.content(tags), b'{"tags": ["wood", "old"]}')
        # It isn't among its folder's entries, and it's listed by its own path.
        self.assertEqual(await self.names("Props/Crate"), ["Crate.usd"])
        self.assertEqual(await self.names("Props/Crate/.asset_info"), ["Crate.usd.png", "assets.json"])
        # The library's own folder has one too, and what isn't the server's has any name there.
        for path in (
            ".asset_info/assets.json",
            ".asset_info/revisions.json",
            "Props/.asset_info/labels.json",
            "Props/.asset_info/Crate.gltf.textures/wood.png",
            "Props/.thumbs/256x256/Crate.usd.png",
        ):
            await self.save(path, b"{}", base="none")
        # A thumbnail is renamed with its file, and removed.
        renamed = "Props/Crate/.asset_info/Box.usd.png"
        self.assertEqual((await self.move(thumbnail, renamed)).status_code, 200)
        self.assertEqual((await self.content(thumbnail), await self.content(renamed)), (None, b"png"))
        self.assertEqual((await self.wim.delete(f"{SHOW}/files/{renamed}")).status_code, 200)
        self.assertIsNone(await self.content(renamed))


class FewAtOnce(Writer):
    folder_limit = 3

    async def test_more_files_than_one_call_takes(self) -> None:
        files = [{"path": f"Props/{i}.usd", "size": 3, "sha256": sha256(b"abc")} for i in range(4)]
        self.assertEqual(len(await self.ask(*files[:3])), 3)
        self.refused(await self.wim.post(f"{SHOW}/uploads", json={"files": files}), 400, "too_many")


class Removing(Writer):
    async def test_a_delete_and_the_file_brought_back(self) -> None:
        await self.save(KEY, ONE)
        await self.save(KEY, TWO)
        answered = await self.wim.delete(f"{SHOW}/files/{KEY}")
        self.assertEqual(answered.status_code, 200, answered.text)
        removed = answered.json()
        self.assertEqual((removed["path"], removed["marker"]), (KEY, True))
        self.assertEqual(await self.deliver(), [1])
        self.assertEqual(await self.names(), [])
        self.refused(await self.api.get(f"{SHOW}/files/{KEY}"), 404, "not_found")
        # Both versions are still in the store, under the marker.
        versions = await self.store.versions("show", KEY)
        self.assertEqual(
            [(version.delete_marker, version.size) for version in versions],
            [(True, 0), (False, len(TWO)), (False, len(ONE))],
        )
        self.assertEqual(versions[0].version, removed["version"])

        # Removing the marker, which any S3 tool can, brings the file back as it was.
        await self.store.delete("show", KEY, version=removed["version"])
        self.assertEqual(await self.deliver(), [1])
        self.assertEqual(await self.names("Props/My Crate"), ["a+b (1) Größe.usd"])
        self.assertEqual(await self.content(KEY), TWO)

    async def test_what_cant_be_removed(self) -> None:
        await self.save("Props/Crate/Crate.usd", ONE)
        self.refused(await self.wim.delete(f"{SHOW}/files/Props/nothing.usd"), 404, "not_found")
        self.assertIn(
            "is a folder", self.refused(await self.wim.delete(f"{SHOW}/files/Props/Crate"), 400, "not_a_file")
        )
        self.refused(await self.wim.delete(f"{SHOW}/files/.asset_info/assets.json"), 404, "not_found")
        # The server's own aren't a client's to remove, there or not.
        self.refused(await self.wim.delete(f"{SHOW}/files/.asset_info/labels.json"), 400, "bad_path")
        own = "Props/Crate/.asset_info/revisions/Crate.usd/1.json"
        await self.write(own, b"{}")
        self.refused(await self.wim.delete(f"{SHOW}/files/{own}"), 400, "bad_path")
        self.assertEqual(await self.content(own), b"{}")
        self.refused(await self.wim.delete(f"{SHOW}/files/"), 400, "bad_path")
        # Removed once, it isn't there to remove again.
        self.assertEqual((await self.wim.delete(f"{SHOW}/files/Props/Crate/Crate.usd")).status_code, 200)
        self.refused(await self.wim.delete(f"{SHOW}/files/Props/Crate/Crate.usd"), 404, "not_found")

    async def test_a_file_the_index_hasnt_heard_of_is_removed_too(self) -> None:
        await self.write(KEY, ONE)
        self.assertEqual((await self.wim.delete(f"{SHOW}/files/{KEY}")).status_code, 200)
        self.assertIsNone(await self.content(KEY))


class Moving(Writer):
    async def ended(self, move: str) -> dict:
        """The move, once it's through."""
        await self.app.state.moves.wait(self.app.state.moves.get(move))
        answered = await self.api.get(f"{SHOW}/moves/{move}")
        self.assertEqual(answered.status_code, 200, answered.text)
        return answered.json()

    async def test_a_file_is_moved(self) -> None:
        await self.save(KEY, ONE)
        answered = await self.move(KEY, "Props/Renamed/Crate v2.usd")
        self.assertEqual(answered.status_code, 200, answered.text)
        moved = answered.json()
        self.assertEqual((moved["state"], moved["from"], moved["to"]), ("done", KEY, "Props/Renamed/Crate v2.usd"))
        self.assertEqual((moved["folder"], moved["files"], moved["copied"], moved["removed"]), (False, 1, 1, 1))
        self.assertEqual(moved["failed"], [])
        # A copy and a delete in the store: two events, and the index follows.
        self.assertEqual(await self.deliver(), [1, 1])
        self.assertEqual(await self.names("Props"), ["Renamed/"])
        self.assertEqual(await self.content("Props/Renamed/Crate v2.usd"), ONE)
        facts = (await self.api.head(f"{SHOW}/files/Props/Renamed/Crate v2.usd")).headers
        self.assertEqual((facts["etag"], facts["x-usdcc-sha256"]), (md5_etag(ONE), sha256(ONE)))
        # Who wrote it stays who wrote it. The old path's versions are under a marker.
        self.assertEqual((await self.store.head("show", "Props/Renamed/Crate v2.usd")).metadata, {"by": "wim"})
        self.assertEqual([v.delete_marker for v in await self.store.versions("show", KEY)], [True, False])
        # A move of one file is asked about like any other.
        self.assertEqual((await self.ended(moved["id"]))["state"], "done")

    async def test_what_cant_be_moved(self) -> None:
        await self.save("Props/a.usd", ONE)
        await self.save("Props/b.usd", TWO)
        await self.save("Props/Crate/Crate.usd", ONE)
        self.assertIn("is there already", self.refused(await self.move("Props/a.usd", "Props/b.usd"), 409, "exists"))
        self.refused(await self.move("Props/a.usd", "Props/Crate"), 409, "exists")
        self.refused(await self.move("Props/nothing.usd", "Props/c.usd"), 404, "not_found")
        self.refused(await self.move("Props/a.usd", "Props/a.usd"), 400, "bad_request")
        self.refused(await self.move("Props/Crate", "Props/Crate/Inside"), 400, "bad_request")
        self.refused(await self.move("Props/Crate/Inside", "Props/Crate"), 400, "bad_request")
        self.refused(await self.move("Props/a.usd", "Props/b.usd/a.usd"), 400, "not_a_folder")
        # Nothing is moved onto what the server keeps for itself, or out of it.
        self.refused(await self.move("Props/a.usd", ".asset_info/labels.json"), 400, "bad_path")
        self.refused(await self.move("Props/a.usd", "Props/.asset_info/revisions/a.usd/9.json"), 400, "bad_path")
        self.refused(await self.move("Props/Crate", "Props/.asset_info/revisions"), 400, "bad_path")
        await self.write("Props/.asset_info/revisions/a.usd/labels.json", b"{}")
        self.refused(await self.move("Props/.asset_info/revisions/a.usd/labels.json", "Props/c.json"), 400, "bad_path")
        self.refused(await self.move("Props/.asset_info/revisions", "Props/Mine"), 400, "bad_path")
        # A folder's `.asset_info` goes with the folder only: a move neither takes it nor makes one.
        self.assertIn("goes with its folder", self.refused(await self.move("Props/.asset_info", "X"), 400, "bad_path"))
        self.refused(await self.move("Props/Crate", "Props/.asset_info"), 400, "bad_path")
        self.refused(await self.move("Props/Crate", ".asset_info"), 400, "bad_path")
        self.refused(await self.move("Props/a.usd", "Props/Crate/.asset_info"), 400, "bad_path")
        self.refused(await self.move("", "Props/c.usd"), 400, "bad_path")
        self.refused(await self.wim.post(f"{SHOW}/move", json={"from": "Props/a.usd"}), 400, "bad_request")
        # Nothing moved.
        self.assertEqual((await self.content("Props/a.usd"), await self.content("Props/b.usd")), (ONE, TWO))
        self.refused(await self.api.get(f"{SHOW}/moves/nothing"), 404, "not_found")

    async def test_a_folder_is_moved_as_a_job(self) -> None:
        names = [f"f{i:02d}.usd" for i in range(25)]
        for name in names:
            await self.write(f"Props/Old/{name}", name.encode())
        await self.write("Props/Old/tex/wood.png", b"wood")
        await self.write("Props/Old/.asset_info/assets.json", b"{}")
        await self.write("Props/Older.usd", b"beside it, and not of it")
        await self.deliver()

        # Held at its first copy, so what a running move answers can be looked at.
        gate = asyncio.Event()
        real_copy = self.store.copy

        async def copy(*args: object, **more: object) -> object:
            await gate.wait()
            return await real_copy(*args, **more)

        with mock.patch.object(self.store, "copy", copy):
            answered = await self.move("Props/Old", "Sets/New")
            self.assertEqual(answered.status_code, 202, answered.text)
            started = answered.json()
            self.assertEqual((started["state"], started["folder"], started["removed"]), ("running", True, 0))
            for _ in range(100):
                running = (await self.api.get(f"{SHOW}/moves/{started['id']}")).json()
                if running["files"]:
                    break
                await asyncio.sleep(0)
            self.assertEqual((running["state"], running["files"], running["copied"]), ("running", 27, 0))
            # Nothing else is moved into, out of or over it meanwhile.
            for source, target in (
                ("Props/Old/f00.usd", "x.usd"),
                ("Props", "Other"),
                ("Props/Older.usd", "Sets/New/a"),
            ):
                self.assertIn("is being moved", self.refused(await self.move(source, target), 409, "busy"))
            # A move in another library is another library's.
            self.refused(await self.api.get(f"/api/v1/libraries/other/moves/{started['id']}"), 403, "not_allowed")
            gate.set()
            ended = await self.ended(started["id"])
        self.assertEqual((ended["state"], ended["files"], ended["copied"], ended["removed"]), ("done", 27, 27, 27))
        self.assertEqual(ended["failed"], [])

        self.assertEqual(sum(await self.deliver()), 54)
        self.assertEqual(await self.names("Props"), ["Older.usd"])
        self.assertEqual(await self.names("Sets/New"), [*names, "tex/"])
        self.assertEqual(await self.content("Sets/New/f07.usd"), b"f07.usd")
        self.assertEqual(await self.content("Sets/New/tex/wood.png"), b"wood")
        # What the server keeps beside the files went with them.
        self.assertEqual(await self.content("Sets/New/.asset_info/assets.json"), b"{}")
        self.assertIsNone(await self.content("Props/Old/.asset_info/assets.json"))

    async def test_a_copy_that_fails_leaves_everything_where_it_was(self) -> None:
        for name in ("a.usd", "b.usd", "c.usd"):
            await self.write(f"Props/Old/{name}", name.encode())
        await self.deliver()
        real_copy = self.store.copy

        async def copy(bucket: str, source: str, key: str, **more: object) -> object:
            if source.endswith("b.usd"):
                raise StoreError(500, "InternalError", "a disk of the store's, by its own name")
            return await real_copy(bucket, source, key, **more)

        with mock.patch.object(self.store, "copy", copy), self.assertLogs("usdcc_assetserver", "WARNING"):
            started = (await self.move("Props/Old", "Props/New")).json()
            ended = await self.ended(started["id"])
        self.assertEqual((ended["state"], ended["files"], ended["copied"], ended["removed"]), ("failed", 3, 0, 0))
        # Which file, and no word of the store's own.
        self.assertEqual(ended["failed"], [{"path": "Props/Old/b.usd", "why": "the store refused it (InternalError)"}])
        await self.deliver()
        self.assertEqual(await self.names("Props"), ["Old/"])
        self.assertEqual(await self.names("Props/Old"), ["a.usd", "b.usd", "c.usd"])
        for name in ("a.usd", "b.usd", "c.usd"):
            self.assertIsNone(await self.content(f"Props/New/{name}"))
        # It can be tried again.
        self.assertEqual((await self.ended((await self.move("Props/Old", "Props/New")).json()["id"]))["state"], "done")

    async def test_a_delete_that_fails_leaves_that_file_in_both_places(self) -> None:
        for name in ("a.usd", "b.usd"):
            await self.write(f"Props/Old/{name}", name.encode())
        real_delete = self.store.delete

        async def delete(bucket: str, key: str, **more: object) -> object:
            if key == "Props/Old/b.usd":
                raise StoreError(0, "Unreachable", "The store didn't answer")
            return await real_delete(bucket, key, **more)

        with mock.patch.object(self.store, "delete", delete), self.assertLogs("usdcc_assetserver", "WARNING"):
            ended = await self.ended((await self.move("Props/Old", "Props/New")).json()["id"])
        self.assertEqual((ended["state"], ended["copied"], ended["removed"]), ("failed", 2, 1))
        (failed,) = ended["failed"]
        self.assertEqual(failed["path"], "Props/Old/b.usd")
        self.assertIn("it's at 'Props/New/b.usd' too", failed["why"])
        self.assertEqual(
            (await self.content("Props/Old/b.usd"), await self.content("Props/New/b.usd")), (b"b.usd", b"b.usd")
        )
        self.assertIsNone(await self.content("Props/Old/a.usd"))

    async def test_a_file_whose_move_the_store_refuses(self) -> None:
        await self.save("Props/a.usd", ONE)
        self.fake.broken = True
        with self.assertLogs("usdcc_assetserver", "WARNING"):
            self.refused(await self.move("Props/a.usd", "Props/b.usd"), 502, "store_refused")
        self.fake.broken = False
        self.assertEqual(await self.content("Props/a.usd"), ONE)

    async def test_a_server_that_stops_ends_its_moves(self) -> None:
        await self.write("Props/Old/a.usd", ONE)
        gate = asyncio.Event()

        async def copy(*_: object, **__: object) -> object:
            await gate.wait()
            raise AssertionError("never copied")

        with mock.patch.object(self.store, "copy", copy):
            started = (await self.move("Props/Old", "Props/New")).json()
            await asyncio.sleep(0)
            await self.app.state.moves.stop()
        ended = self.app.state.moves.get(started["id"])
        self.assertEqual((ended.state, ended.removed), (moves.FAILED, 0))
        self.assertEqual(await self.content("Props/Old/a.usd"), ONE)


if __name__ == "__main__":
    unittest.main()
