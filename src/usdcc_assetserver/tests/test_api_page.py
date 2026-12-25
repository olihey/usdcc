"""What the server's page needs of the API (docs/done/ASSET_SERVER_WEB.md): the page itself and its headers,
many files removed at once, downloads under a file's name, and files published into a new folder."""

from __future__ import annotations

import re
import sys
import unittest
from datetime import timedelta
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from api_server import SHOW, Server

from usdcc_assetserver.api.web import FOLDER


class ThePage(Server):
    async def test_a_browser_is_sent_to_it_and_a_program_isnt(self) -> None:
        sent = await self.nobody.get("/", headers={"Accept": "text/html,application/xhtml+xml,*/*;q=0.8"})
        self.assertEqual((sent.status_code, sent.headers["location"]), (302, "ui/"))
        for accept in ("*/*", "application/json"):
            told = await self.nobody.get("/", headers={"Accept": accept})
            self.assertEqual((told.status_code, told.json()["name"]), (200, "usdcc-assetserver"))
        self.assertEqual((await self.nobody.head("/", headers={"Accept": "text/html"})).status_code, 200)

    async def test_its_files_say_what_they_may_load(self) -> None:
        for path in ("/ui/", "/ui/js/app.js", "/ui/usdcc.css"):
            got = await self.nobody.get(path)
            self.assertEqual(got.status_code, 200, path)
            policy = got.headers["content-security-policy"]
            self.assertIn("default-src 'none'", policy)
            self.assertIn("connect-src 'self' https://store.studio.test;", policy)
            self.assertNotIn("unsafe", policy)
            self.assertEqual(got.headers["x-content-type-options"], "nosniff")
        self.assertTrue((await self.nobody.get("/ui/js/app.js")).headers["content-type"].startswith("text/javascript"))
        for path in ("/ui/nothing.js", "/ui/../auth.py", "/ui/%2e%2e/auth.py"):
            self.refused(await self.nobody.get(path), 404, "not_found")

    def test_it_has_all_it_names_and_nothing_the_policy_stops(self) -> None:
        for file in [FOLDER / "index.html", *FOLDER.rglob("*.css"), *FOLDER.rglob("*.js")]:
            text = file.read_text(encoding="utf-8")
            with self.subTest(file=file.name):
                for named in re.findall(r"""(?:src|href)="([^"#]+)"|from "(\.[^"]+)"|url\("?([^")]+)"?\)""", text):
                    self.assertTrue((file.parent / next(filter(None, named))).is_file(), named)
                self.assertNotRegex(text, r"""(?i)innerHTML|outerHTML|insertAdjacentHTML|document\.write|\seval\(""")
                if file.suffix == ".html":
                    self.assertNotRegex(text, r"(?i)\sstyle=|\son[a-z]+=|<style|<script(?![^>]*\ssrc=)")


class Removing(Server):
    def setUp(self) -> None:
        super().setUp()
        self.wim = self.a_client(self.users.add("wim", "show", ["read", "write"]))

    async def asyncSetUp(self) -> None:
        await super().asyncSetUp()
        for path in ("Props/Crate/Crate.usd", "Props/Crate/tex/wood.png", "Props/Barrel.usd", "Props/Crates.usd"):
            await self.write(path)
        await self.deliver()

    async def asyncTearDown(self) -> None:
        await self.wim.aclose()
        await super().asyncTearDown()

    async def remove(self, *paths: str) -> dict:
        started = await self.wim.post(f"{SHOW}/remove", json={"paths": paths})
        self.assertEqual(started.status_code, 202, started.text)
        removes = self.app.state.removes
        await removes.wait(removes.get(started.json()["id"]))
        return (await self.wim.get(f"{SHOW}/removes/{started.json()['id']}")).json()

    async def test_a_folder_and_a_file(self) -> None:
        done = await self.remove("Props/Crate", "Props/Barrel.usd", "Props/Crate")
        self.assertEqual((done["state"], done["files"], done["removed"], done["failed"]), ("done", 3, 3, []))
        await self.deliver()
        self.assertEqual(await self.names("Props"), ["Crates.usd"])

    async def test_an_asset_info_is_removed_but_for_what_the_server_keeps_there(self) -> None:
        published = await self.wim.post(f"{SHOW}/revisions/Props/Crates.usd", json={})
        self.assertEqual(published.status_code, 201, published.text)
        root = self.a_client(self.users.add("root", "show", ["admin"]))
        listed = await root.put(f"{SHOW}/labels", json={"labels": [{"name": "approved", "color": "green"}]})
        await root.aclose()
        self.assertEqual(listed.status_code, 200, listed.text)
        for path in ("Props/.asset_info/assets.json", "Props/.asset_info/Crates.usd.png", ".asset_info/assets.json"):
            await self.write(path, b"{}")
        await self.deliver()
        self.assertEqual(await self.names("Props/.asset_info"), ["Crates.usd.png", "assets.json", "revisions/"])

        done = await self.remove("Props/.asset_info", ".asset_info")
        self.assertEqual((done["state"], done["files"], done["removed"], done["failed"]), ("done", 3, 3, []))
        await self.deliver()
        # The revision is read still, and the library has its labels.
        self.assertEqual(await self.names("Props/.asset_info"), ["revisions/"])
        self.assertEqual(await self.names(".asset_info"), ["labels.json"])
        pinned = await self.api.get(f"{SHOW}/files/Props/Crates.usd@1")
        self.assertEqual((await self.plain.get(pinned.headers["location"])).status_code, 200)
        kept = (await self.api.get(f"{SHOW}/labels")).json()["labels"]
        self.assertEqual([label["name"] for label in kept], ["approved"])

    async def test_revisions_are_read_still_and_the_folder_isnt_listed(self) -> None:
        published = await self.wim.post(f"{SHOW}/revisions/Props/Crate/Crate.usd", json={})
        self.assertEqual(published.status_code, 201, published.text)
        await self.deliver()
        self.assertEqual((await self.remove("Props/Crate"))["state"], "done")
        await self.deliver()
        self.assertEqual(await self.names("Props"), ["Barrel.usd", "Crates.usd"])
        pinned = await self.api.get(f"{SHOW}/files/Props/Crate/Crate.usd@1")
        self.assertEqual((await self.plain.get(pinned.headers["location"])).status_code, 200)
        # And it's listed again with a file in it.
        await self.write("Props/Crate/New.usd")
        await self.deliver()
        self.assertEqual(await self.names("Props"), ["Barrel.usd", "Crate/", "Crates.usd"])
        # As a scan finds it too.
        await self.remove("Props/Crate")
        self.posts.clear()
        self.now += timedelta(hours=1)
        await self.libraries.scan("show")
        self.assertEqual(await self.names("Props"), ["Barrel.usd", "Crates.usd"])

    async def test_what_is_refused(self) -> None:
        url = f"{SHOW}/remove"
        self.refused(await self.api.post(url, json={"paths": ["Props"]}), 403, "not_allowed")
        self.refused(await self.wim.post(url, json={"paths": []}), 400, "bad_request")
        self.refused(await self.wim.post(url, json={"paths": [""]}), 400, "bad_path")
        # What the server keeps for itself, and a folder's `.asset_info` that isn't there.
        self.refused(await self.wim.post(url, json={"paths": [".asset_info/labels.json"]}), 400, "bad_path")
        self.refused(await self.wim.post(url, json={"paths": ["Props/.asset_info/revisions"]}), 400, "bad_path")
        self.refused(await self.wim.post(url, json={"paths": ["Props/.asset_info"]}), 404, "not_found")
        self.refused(await self.wim.post(url, json={"paths": ["Props/Crates.usd@1"]}), 400, "pinned")
        # One that isn't there, and nothing is removed.
        self.refused(await self.wim.post(url, json={"paths": ["Props/Crate", "Props/No.usd"]}), 404, "not_found")
        self.assertEqual(self.posts, [])
        self.refused(await self.wim.get(f"{SHOW}/removes/none"), 404, "not_found")

    async def test_a_store_that_refuses_is_said(self) -> None:
        started = await self.wim.post(f"{SHOW}/remove", json={"paths": ["Props/Barrel.usd"]})
        self.fake.broken = True
        removes = self.app.state.removes
        with self.assertLogs("usdcc_assetserver", "WARNING"):
            done = await removes.wait(removes.get(started.json()["id"]))
        self.fake.broken = False
        self.assertEqual((done.state, done.removed, done.failed[0][0]), ("failed", 0, "Props/Barrel.usd"))


class Reading(Removing):
    async def test_a_download_has_the_files_name(self) -> None:
        await self.write("Props/My Crate é.usd")
        await self.deliver()
        await self.wim.post(f"{SHOW}/revisions/Props/My Crate é.usd", json={})
        paths = ["Props/My Crate é.usd", "Props/My Crate é.usd@1"]
        got = (await self.api.post(f"{SHOW}/urls", json={"paths": paths, "download": True})).json()["files"]
        self.assertEqual([file["path"] for file in got], paths)
        for file in got:
            asked = parse_qs(urlsplit(file["url"]).query)
            self.assertEqual(
                asked["response-content-disposition"], ["attachment; filename*=UTF-8''My%20Crate%20%C3%A9.usd"]
            )
            self.assertEqual((await self.plain.get(file["url"])).status_code, 200)
        plain = (await self.api.post(f"{SHOW}/urls", json={"paths": paths[:1]})).json()["files"][0]["url"]
        self.assertNotIn("disposition", plain)
        refused = await self.api.post(f"{SHOW}/urls", json={"folder": "Props", "download": True})
        self.refused(refused, 400, "bad_request")

    async def test_a_file_the_index_hasnt_heard_of_is_downloaded(self) -> None:
        await self.write("Props/New.usd")
        paths = ["Props/New.usd", "Props/None.usd"]
        got = (await self.api.post(f"{SHOW}/urls", json={"paths": paths, "download": True})).json()
        self.assertEqual(([file["path"] for file in got["files"]], got["missing"]), (paths[:1], paths[1:]))
        self.assertEqual((await self.plain.get(got["files"][0]["url"])).status_code, 200)

    async def test_files_in_a_folder_the_index_hasnt_heard_of_are_published_together(self) -> None:
        await self.write("Props/Lamp/Lamp.usd")
        await self.write("Props/Lamp/glass.png")
        files = {"files": ["Lamp.usd", "glass.png"]}
        done = await self.wim.post(f"{SHOW}/revisions/Props/Lamp", json=files)
        self.assertEqual(done.status_code, 201, done.text)
        self.assertEqual(len({made["publish"] for made in done.json()["published"]}), 1)
        self.refused(await self.wim.post(f"{SHOW}/revisions/Props/Nope", json=files), 404, "not_found")


if __name__ == "__main__":
    unittest.main()
