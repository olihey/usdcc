"""The API's reading calls and its logins, on the S3 store in memory
(docs/in-progress/ASSET_SERVER_IMPLEMENTATION.md §5.2)."""

from __future__ import annotations

import asyncio
import json
import sys
import unittest
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))

from api_server import KEYS, SHOW, STORE_TOKEN, Server, md5_etag, sha256

from usdcc_assetserver.library import is_hidden, is_path

KEY = "Props/My Crate/a+b (1) Größe.usd"


class Reading(Server):
    async def test_what_the_server_is(self) -> None:
        answered = await self.api.get("/api/v1")
        self.assertEqual(answered.status_code, 200, answered.text)
        info = answered.json()
        self.assertEqual(
            (info["name"], info["user"], info["can"]),
            ("usdcc-assetserver", "anna", ["read", "write", "revisions", "labels", "remove", "users", "libraries"]),
        )
        self.assertEqual((info["folder_limit"], info["url_seconds"]), (1000, 300))
        # The libraries anna may do something in, each with where its calls are.
        self.assertEqual(
            info["libraries"],
            [{"name": "show", "url": "https://assets.studio.test/api/v1/libraries/show", "rights": ["read"]}],
        )
        everywhere = self.a_client(self.users.add("root", "*", ["admin"]))
        self.addAsyncCleanup(everywhere.aclose)
        libraries = (await everywhere.get("/api/v1")).json()["libraries"]
        self.assertEqual([library["name"] for library in libraries], ["show", "other"])
        self.assertEqual(libraries[1]["rights"], ["admin", "labels", "meta", "read", "write"])

    async def test_a_file_an_s3_tool_put_there_a_second_ago(self) -> None:
        data = b"#usda 1.0\n(the crate)\n"
        await self.write(KEY, data)
        self.assertEqual(await self.deliver(), [1])

        self.assertEqual(await self.names(), ["Props/"])
        answered = await self.api.get(f"{SHOW}/tree/Props/My Crate")
        (entry,) = answered.json()["entries"]
        self.assertEqual((entry["name"], entry["folder"], entry["size"]), ("a+b (1) Größe.usd", False, len(data)))
        self.assertEqual((entry["sha256"], entry["time"]), (sha256(data), "2026-12-11T10:15:00.000Z"))
        self.assertEqual(entry["etag"], md5_etag(data))
        self.assertNotIn("next", answered.json())

        # The file itself: a redirect to the store, by the address artists reach it at.
        answered = await self.api.get(f"{SHOW}/files/{KEY}")
        self.assertEqual((answered.status_code, answered.headers["cache-control"]), (307, "no-store"))
        url = answered.headers["location"]
        self.assertTrue(url.startswith("https://store.studio.test/show/Props/My%20Crate/"), url)
        signed = parse_qs(urlsplit(url).query)
        self.assertEqual((signed["X-Amz-Expires"], signed["X-Amz-SignedHeaders"]), (["300"], ["host"]))
        self.assertNotIn(KEYS.secret_key, url)
        self.assertNotIn(self.token, url)
        # Asked of the store with no login, it's the file. With the user's token, the store refuses.
        self.assertEqual((await self.plain.get(url)).content, data)
        self.assertEqual((await self.plain.get(url, headers={"Range": "bytes=0-4"})).content, b"#usda")
        with_login = {"Authorization": f"Bearer {self.token}"}
        self.assertEqual((await self.plain.get(url, headers=with_login)).status_code, 400)

    async def test_a_files_facts(self) -> None:
        data = b"#usda 1.0\n"
        await self.write(KEY, data)
        await self.deliver()
        answered = await self.api.head(f"{SHOW}/files/{KEY}")
        self.assertEqual((answered.status_code, answered.content), (200, b""))
        facts = answered.headers
        self.assertEqual((facts["x-usdcc-kind"], facts["x-usdcc-size"]), ("file", str(len(data))))
        self.assertEqual(facts["x-usdcc-sha256"], sha256(data))
        self.assertEqual((facts["etag"], facts["last-modified"]), (md5_etag(data), "Fri, 11 Dec 2026 10:15:00 GMT"))

        folder = await self.api.head(f"{SHOW}/files/Props/My Crate")
        self.assertEqual((folder.status_code, folder.headers["x-usdcc-kind"]), (200, "folder"))
        self.assertNotIn("x-usdcc-size", folder.headers)
        self.assertEqual((await self.api.head(f"{SHOW}/files/Props/Nothing.usd")).status_code, 404)

    async def test_what_isnt_there_or_isnt_asked_right(self) -> None:
        # A library with nothing in it has its own folder.
        answered = await self.api.get(f"{SHOW}/tree")
        self.assertEqual(answered.json(), {"folder": "", "entries": []})
        await self.write("Props/Crate/Crate.usd")
        await self.deliver()
        self.refused(await self.api.get(f"{SHOW}/files/Props/Nothing.usd"), 404, "not_found")
        self.refused(await self.api.get(f"{SHOW}/files/Props/Crate"), 400, "not_a_file")
        self.refused(await self.api.get(f"{SHOW}/files/Props//Crate.usd"), 400, "bad_path")
        self.refused(await self.api.get(f"{SHOW}/tree/Nothing"), 404, "not_found")
        self.refused(await self.api.get(f"{SHOW}/tree/Props/Crate/Crate.usd"), 400, "not_a_folder")
        self.refused(await self.api.get(f"{SHOW}/tree", params={"limit": 0}), 400, "bad_request")
        self.refused(await self.api.get(f"{SHOW}/tree", params={"after": "nonsense"}), 400, "bad_request")
        self.refused(await self.api.get("/api/v1/nothing"), 404, "not_found")
        self.refused(await self.api.put(f"{SHOW}/files/Props/Crate/Crate.usd"), 405, "not_this_way")
        # A folder's path with a slash after it is the folder.
        self.assertEqual(await self.names("Props/"), ["Crate/"])

    async def test_the_index_is_a_moment_behind_the_store(self) -> None:
        # Written, and its event not here yet: the file is there for who asks for it by name.
        await self.write("Props/New.usd", b"new")
        self.assertEqual(await self.names(), [])
        answered = await self.api.get(f"{SHOW}/files/Props/New.usd")
        self.assertEqual(answered.status_code, 307, answered.text)
        self.assertEqual((await self.plain.get(answered.headers["location"])).content, b"new")
        facts = (await self.api.head(f"{SHOW}/files/Props/New.usd")).headers
        self.assertEqual((facts["x-usdcc-size"], facts["x-usdcc-sha256"]), ("3", sha256(b"new")))

    async def test_many_files_at_once(self) -> None:
        for path in ("Props/Crate/Crate.usd", "Props/Crate/textures/wood.png", "Props/Crate/.asset_info/thumb.png"):
            await self.write(path, path.encode())
        await self.write("Props/Barrel.usd")
        await self.deliver()

        asked = {"paths": ["Props/Crate/Crate.usd", "Props/Nothing.usd", "Props/Crate/.asset_info/thumb.png"]}
        answered = await self.api.post(f"{SHOW}/urls", json=asked)
        self.assertEqual(answered.status_code, 200, answered.text)
        found = answered.json()
        self.assertEqual((found["missing"], found["expires"]), (["Props/Nothing.usd"], 300))
        self.assertEqual([f["path"] for f in found["files"]], [asked["paths"][0], asked["paths"][2]])
        for file in found["files"]:
            self.assertEqual((await self.plain.get(file["url"])).content, file["path"].encode())
            self.assertEqual((file["size"], file["sha256"]), (len(file["path"]), sha256(file["path"].encode())))

        # A folder is every file in it and below, but not what's in a dot-folder.
        found = (await self.api.post(f"{SHOW}/urls", json={"folder": "Props/Crate"})).json()
        self.assertEqual(
            [f["path"] for f in found["files"]], ["Props/Crate/Crate.usd", "Props/Crate/textures/wood.png"]
        )
        inside = (await self.api.post(f"{SHOW}/urls", json={"folder": "Props/Crate/.asset_info"})).json()
        self.assertEqual([f["path"] for f in inside["files"]], ["Props/Crate/.asset_info/thumb.png"])

        self.refused(await self.api.post(f"{SHOW}/urls", json={}), 400, "bad_request")
        self.refused(await self.api.post(f"{SHOW}/urls", json={"paths": [], "folder": ""}), 400, "bad_request")
        self.refused(await self.api.post(f"{SHOW}/urls", json={"paths": "Props"}), 400, "bad_request")
        self.refused(await self.api.post(f"{SHOW}/urls", json={"paths": ["a/../b"]}), 400, "bad_path")
        self.refused(await self.api.post(f"{SHOW}/urls", json={"folder": "Nothing"}), 404, "not_found")

    async def test_a_dot_folder_is_in_the_index_and_not_in_a_listing(self) -> None:
        await self.write("Props/.asset_info/assets.json", b"{}")
        await self.write("Props/.hidden-file")
        await self.write("Props/Crate.usd")
        await self.deliver()
        self.assertEqual(await self.names("Props"), [".hidden-file", "Crate.usd"])
        self.assertEqual(await self.names("Props/.asset_info"), ["assets.json"])
        self.assertEqual((await self.api.get(f"{SHOW}/files/Props/.asset_info/assets.json")).status_code, 307)

    async def test_a_hash_the_index_hasnt_is_asked_of_the_store_once(self) -> None:
        await self.write("Props/Crate.usd", b"crate")
        self.posts.clear()
        await self.libraries.scan("show")
        # A listing has no hashes, so a scan leaves none.
        (entry,) = (await self.api.get(f"{SHOW}/tree/Props")).json()["entries"]
        self.assertNotIn("sha256", entry)
        facts = (await self.api.head(f"{SHOW}/files/Props/Crate.usd")).headers
        self.assertEqual(facts["x-usdcc-sha256"], sha256(b"crate"))
        (entry,) = (await self.api.get(f"{SHOW}/tree/Props")).json()["entries"]
        self.assertEqual(entry["sha256"], sha256(b"crate"))
        asked = len(self.fake.requests)
        await self.api.head(f"{SHOW}/files/Props/Crate.usd")
        self.assertEqual(len(self.fake.requests), asked)

    def test_which_keys_are_paths(self) -> None:
        for path in ("a", "Props/My Crate/a+b (1) Größe.usd", ".asset_info/assets.json", "a/.b/c"):
            self.assertTrue(is_path(path), path)
        for path in ("", "/a", "a/", "a//b", "a/./b", "../a", "a/..", "a\\b", "a/b\n", "a" * 1025):
            self.assertFalse(is_path(path), path)
        hidden = [is_hidden(path) for path in (".asset_info/a.json", "a/.b/c", "a/.b", ".hidden", "a/b")]
        self.assertEqual(hidden, [True, True, False, False, False])

    async def test_a_key_that_is_no_path_is_no_file_of_the_library(self) -> None:
        for key in ("Props//double.usd", "Folder/", "back\\slash.usd", "Props/fine.usd"):
            await self.write(key)
        self.assertEqual(sum(await self.deliver()), 1)
        self.assertEqual(await self.names(), ["Props/"])
        self.assertEqual(await self.names("Props"), ["fine.usd"])
        self.assertEqual((await self.libraries.scan("show")).files, 1)
        self.assertEqual(self.index.count("show"), 1)

    async def test_the_api_describes_itself(self) -> None:
        described = (await self.nobody.get("/openapi.json")).json()
        self.assertEqual(described["info"]["title"], "usdcc asset server")
        tree = described["paths"]["/api/v1/libraries/{library}/tree/{folder}"]["get"]
        self.assertEqual(
            {p["name"] for p in tree["parameters"]}, {"library", "folder", "after", "limit", "whole", "label"}
        )
        self.assertIn("307", described["paths"]["/api/v1/libraries/{library}/files/{path}"]["get"]["responses"])
        self.assertIn("Problem", json.dumps(tree["responses"]["404"]))


class Folders(Server):
    async def test_two_thousand_five_hundred_entries_page_to_the_end(self) -> None:
        names = [f"file{i:04}.usd" for i in range(2500)]
        for first in range(0, len(names), 100):
            await asyncio.gather(*(self.write(f"Big/{name}", b"x") for name in names[first : first + 100]))
        self.posts.clear()
        # No event told of them: a scan, in three pages of the store's.
        found = await self.libraries.scan("show")
        self.assertEqual((found.files, found.added, found.changed, found.removed), (2500, 2500, 0, 0))

        seen: list[str] = []
        pages: list[int] = []
        after: str | None = ""
        while after is not None:
            answered = await self.api.get(f"{SHOW}/tree/Big", params={"after": after} if after else {})
            self.assertEqual(answered.status_code, 200, answered.text)
            page = answered.json()
            seen += [entry["name"] for entry in page["entries"]]
            pages.append(len(page["entries"]))
            after = page.get("next")
        self.assertEqual((pages, seen), ([1000, 1000, 500], names))
        # A page is never more than the server's limit, whatever is asked for.
        self.assertEqual(len(await self.names("Big", limit=5000)), 1000)
        self.assertEqual(await self.names("Big", limit=3, after="1file2496.usd"), names[2497:])
        self.refused(await self.api.get(f"{SHOW}/tree/Big", params={"whole": 1}), 400, "too_many")
        self.refused(await self.api.post(f"{SHOW}/urls", json={"folder": "Big"}), 400, "too_many")
        self.refused(await self.api.post(f"{SHOW}/urls", json={"paths": names[:1001]}), 400, "too_many")
        thousand = (await self.api.post(f"{SHOW}/urls", json={"paths": names[:1000]})).json()
        self.assertEqual((len(thousand["files"]), thousand["missing"]), (0, names[:1000]))


class SmallFolders(Server):
    folder_limit = 10

    async def test_whole_at_the_limit_and_one_over(self) -> None:
        for i in range(8):
            await self.write(f"Item/f{i}.png")
        for path in ("Item/textures/a.png", "Item/textures/b.png", "Item/.asset_info/thumb.png", "Item/Item.usd"):
            await self.write(path)
        await self.deliver()
        # Ten entries: nine files and a folder. The dot-folder isn't one of them.
        whole = await self.names("Item", whole=1)
        self.assertEqual((len(whole), whole[-1]), (10, "textures/"))
        # `after` and `limit` mean nothing with `whole`.
        self.assertEqual(await self.names("Item", whole=1, limit=2, after="1f3.png"), whole)

        await self.write("Item/one-more.usd")
        await self.deliver()
        said = self.refused(await self.api.get(f"{SHOW}/tree/Item", params={"whole": 1}), 400, "too_many")
        self.assertIn("more than 10 entries", said)
        # In pages it's listed as ever.
        self.assertEqual(len(await self.names("Item")), 10)
        self.assertEqual(await self.names("Item", after="1one-more.usd"), ["textures/"])


class Logins(Server):
    async def test_a_missing_and_a_wrong_token(self) -> None:
        answered = await self.nobody.get("/api/v1")
        self.refused(answered, 401, "no_token")
        self.assertEqual(answered.headers["www-authenticate"], "Bearer")
        for sent, code in (("Bearer wrong", "bad_token"), (f"Basic {self.token}", "no_token")):
            self.refused(await self.nobody.get("/api/v1", headers={"Authorization": sent}), 401, code)
        # The store's token is no user's.
        as_store = {"Authorization": f"Bearer {STORE_TOKEN}"}
        self.refused(await self.nobody.get("/api/v1", headers=as_store), 401, "bad_token")

    async def test_a_token_taken_back(self) -> None:
        self.assertEqual((await self.api.get("/api/v1")).status_code, 200)
        self.users.remove("anna")
        self.refused(await self.api.get("/api/v1"), 401, "bad_token")

    async def test_a_library_the_user_may_not_read(self) -> None:
        await self.write("Secret.usd", library="other")
        await self.deliver()
        other = "/api/v1/libraries/other"
        for answered in (
            await self.api.get(f"{other}/tree"),
            await self.api.get(f"{other}/files/Secret.usd"),
            await self.api.head(f"{other}/files/Secret.usd"),
            await self.api.post(f"{other}/urls", json={"paths": ["Secret.usd"]}),
        ):
            self.assertEqual(answered.status_code, 403, answered.request.url)
        self.assertIn("'anna' may not read", self.refused(await self.api.get(f"{other}/tree"), 403, "not_allowed"))
        self.refused(await self.api.get("/api/v1/libraries/nothing/tree"), 404, "no_library")
        # Someone who may write and not read is no reader.
        writer = self.a_client(self.users.add("ben", "other", ["write"]))
        self.addAsyncCleanup(writer.aclose)
        self.refused(await writer.get(f"{other}/tree"), 403, "not_allowed")

    async def test_no_call_of_a_clients_answers_without_a_token(self) -> None:
        described = (await self.nobody.get("/openapi.json")).json()
        calls = [(method, path) for path, methods in described["paths"].items() for method in methods]
        self.assertGreaterEqual(len(calls), 7, calls)
        open_to_all = {("get", "/"), ("head", "/"), ("post", "/store-events")}
        for method, path in calls:
            url = path.replace("{library}", "show").replace("{folder}", "Props").replace("{path}", "Props/a.usd")
            answered = await self.nobody.request(method, url, json={})
            if (method, path) in open_to_all:
                self.assertNotEqual(answered.status_code, 401, (method, path))
            else:
                self.assertEqual(answered.status_code, 401, (method, path))
                self.assertTrue(path.startswith("/api/v1"), path)
        # What anyone is told: that a server is here, and how its API is called.
        self.assertEqual(
            (await self.nobody.get("/")).json(), {"name": "usdcc-assetserver", "api": "/api/v1", "page": "/ui/"}
        )
        self.assertEqual((await self.nobody.head("/")).status_code, 200)
        self.assertEqual((await self.nobody.get("/docs")).status_code, 200)


if __name__ == "__main__":
    unittest.main()
