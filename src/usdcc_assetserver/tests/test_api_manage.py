"""Users and libraries over the API (docs/done/ASSET_SERVER_WEB.md §5.4, §5.5): who may, and what's refused."""

from __future__ import annotations

import json
import sys
import tempfile
import threading
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from api_server import ARN, SHOW, Server

from usdcc_assetserver.added import Added, BadAdded, why_not_an_origin
from usdcc_assetserver.api.app import Settings, create_app
from usdcc_assetserver.auth import BadUsers, Users, digest, token_id

USERS = "/api/v1/users"
LIBRARIES = "/api/v1/libraries"
PAGE = "https://assets.studio.test"


class Managing(Server):
    def setUp(self) -> None:
        super().setUp()
        self.root_token = self.users.add("oli", "*", ["admin"])
        self.root = self.a_client(self.root_token)
        # Who runs one library, which isn't running the server.
        self.lead = self.a_client(self.users.add("lea", "show", ["admin"]))

    async def asyncTearDown(self) -> None:
        await self.root.aclose()
        await self.lead.aclose()
        await super().asyncTearDown()


class TheUsers(Managing):
    async def test_only_who_runs_the_server_may(self) -> None:
        calls = [
            ("GET", USERS, None),
            ("POST", USERS, {"name": "wim"}),
            ("PUT", f"{USERS}/anna/libraries", {"libraries": {}}),
            ("POST", f"{USERS}/anna/tokens", {}),
            ("DELETE", f"{USERS}/anna/tokens/x", None),
            ("DELETE", f"{USERS}/anna", None),
            ("GET", LIBRARIES, None),
            ("POST", LIBRARIES, {"name": "matlib"}),
            ("DELETE", f"{LIBRARIES}/other", None),
            ("POST", f"{SHOW}/allow-uploads", {"origin": PAGE}),
        ]
        before = self.users.path.read_text(encoding="utf-8")
        for method, url, body in calls:
            for client, status, code in ((self.nobody, 401, "no_token"), (self.lead, 403, "not_allowed")):
                with self.subTest(method=method, url=url, status=status):
                    self.refused(await client.request(method, url, json=body), status, code)
        self.assertEqual(self.users.path.read_text(encoding="utf-8"), before)
        self.assertEqual(self.libraries.names, ("show", "other"))
        self.assertIs((await self.root.get("/api/v1")).json()["admin"], True)
        self.assertIs((await self.lead.get("/api/v1")).json()["admin"], False)

    async def test_a_user_from_the_first_token_to_the_last(self) -> None:
        made = await self.root.post(
            USERS, json={"name": "wim", "libraries": {"show": ["read", "write"], "other": []}, "note": "laptop"}
        )
        self.assertEqual(made.status_code, 201, made.text)
        first = made.json()["token"]
        wim = self.a_client(first)
        self.addAsyncCleanup(wim.aclose)
        self.assertEqual([one["name"] for one in (await wim.get("/api/v1")).json()["libraries"]], ["show"])

        second = (await self.root.post(f"{USERS}/wim/tokens", json={"note": "farm"})).json()["token"]
        listed = await self.root.get(USERS)
        for token in (first, second, self.root_token):
            self.assertNotIn(token, listed.text)
            self.assertNotIn(digest(token), listed.text)
        found = {user["name"]: user for user in listed.json()["users"]}
        self.assertEqual(sorted(found), ["anna", "lea", "oli", "wim"])
        self.assertEqual(found["wim"]["libraries"], {"show": ["read", "write"]})
        self.assertEqual([token["note"] for token in found["wim"]["tokens"]], ["laptop", "farm"])

        # What they may do, changed with the token they have.
        rights = {"libraries": {"other": ["read"], "show": []}}
        self.assertEqual((await self.root.put(f"{USERS}/wim/libraries", json=rights)).status_code, 204)
        self.assertEqual([one["name"] for one in (await wim.get("/api/v1")).json()["libraries"]], ["other"])

        # One token taken back, and the other goes on.
        taken = found["wim"]["tokens"][0]["id"]
        self.assertEqual((await self.root.delete(f"{USERS}/wim/tokens/{taken}")).status_code, 204)
        self.refused(await wim.get("/api/v1"), 401, "bad_token")
        self.assertIsNotNone(self.users.find(second))
        self.refused(await self.root.delete(f"{USERS}/wim/tokens/{taken}"), 404, "not_found")

        self.assertEqual((await self.root.delete(f"{USERS}/wim")).status_code, 204)
        self.assertIsNone(self.users.find(second))
        self.refused(await self.root.delete(f"{USERS}/wim"), 404, "not_found")

    async def test_what_is_refused(self) -> None:
        self.refused(await self.root.post(USERS, json={"name": "anna"}), 409, "exists")
        self.refused(await self.root.post(USERS, json={"name": "an na"}), 400, "bad_request")
        for libraries in ({"show": ["fly"]}, {"No Library": ["read"]}):
            self.refused(await self.root.post(USERS, json={"name": "wim", "libraries": libraries}), 400, "bad_request")
        self.refused(await self.root.put(f"{USERS}/wim/libraries", json={"libraries": {}}), 404, "not_found")
        self.refused(await self.root.post(f"{USERS}/wim/tokens", json={}), 404, "not_found")

    async def test_somebody_runs_the_server_still(self) -> None:
        mine = token_id(digest(self.root_token))
        takes_away = [
            ("DELETE", f"{USERS}/oli", None),
            ("DELETE", f"{USERS}/oli/tokens/{mine}", None),
            ("PUT", f"{USERS}/oli/libraries", {"libraries": {"*": ["read"]}}),
        ]
        for method, url, body in takes_away:
            self.refused(await self.root.request(method, url, json=body), 409, "last_admin")
        # A second one without a token can't log in, so doesn't count.
        token = (await self.root.post(USERS, json={"name": "wim", "libraries": {"*": ["admin"]}})).json()["token"]
        await self.root.delete(f"{USERS}/wim/tokens/{token_id(digest(token))}")
        self.refused(await self.root.delete(f"{USERS}/oli"), 409, "last_admin")
        await self.root.post(f"{USERS}/wim/tokens", json={})
        self.assertEqual((await self.root.delete(f"{USERS}/oli")).status_code, 204)

    async def test_a_broken_file_is_said_without_its_path(self) -> None:
        self.users.path.write_text("{}", encoding="utf-8")
        with self.assertLogs("usdcc_assetserver", "ERROR"):
            said = self.refused(await self.root.get(USERS), 500, "users_file")
        self.assertNotIn(str(self.users.path), said)


class TwoWriters(unittest.TestCase):
    def test_neither_loses_the_others_change(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = Path(folder.name) / "users.json"

        # Each has its own Users, as the server and the command have.
        def add(who: str) -> None:
            users = Users(path)
            for number in range(20):
                users.add(f"{who}{number}", "show", ["read"])

        threads = [threading.Thread(target=add, args=(who,)) for who in "abc"]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        self.assertEqual(len(Users(path).all()), 60)

    def test_a_file_from_before_notes(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = Path(folder.name) / "users.json"
        entry = {"tokens": [{"sha256": digest("uas_x"), "made": "2026-12-11T10:15:00Z"}], "libraries": {}}
        path.write_text(json.dumps({"format": "usdcc-assetserver-users", "version": 1, "users": {"anna": entry}}))
        users = Users(path)
        (held,) = users.find("uas_x").held
        self.assertEqual((held.id, held.note), (token_id(digest("uas_x")), ""))
        users.add_token("anna", "farm")
        self.assertIsNotNone(users.find("uas_x"))
        with self.assertRaises(BadUsers):
            users.remove_token("anna", "")


class TheLibraries(Managing):
    def setUp(self) -> None:
        super().setUp()
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.added = Added(Path(folder.name) / "libraries.json", fixed=["show", "other"])
        self.app = create_app(
            self.libraries, self.users, Settings(events_token="the-stores-token", events=ARN), self.added
        )
        self.root = self.a_client(self.root_token)

    async def managed(self, name: str) -> dict:
        found = (await self.root.get(LIBRARIES, params={"origin": PAGE})).json()["libraries"]
        return next(library for library in found if library["name"] == name)

    async def test_one_is_made_used_and_taken_off(self) -> None:
        made = await self.root.post(LIBRARIES, json={"name": "matlib", "origin": PAGE})
        self.assertEqual(made.status_code, 201, made.text)
        await self.libraries.scanned("matlib")
        self.assertEqual(
            await self.managed("matlib"),
            {
                "name": "matlib",
                "state": "served",
                "fixed": False,
                "files": 0,
                "scanned": "2026-12-11T10:15:00.000Z",
                "scanning": False,
                "reports": True,
                "uploads": True,
            },
        )
        self.assertTrue(self.fake.buckets["matlib"].versioning)
        self.assertEqual(Added(self.added.path).names(), ["matlib"])

        # It's a library as the others are: its events are taken, and its files listed.
        await self.write("wood.mtlx", library="matlib")
        self.assertEqual(await self.deliver(), [1])
        listed = (await self.root.get(f"{LIBRARIES}/matlib/tree")).json()["entries"]
        self.assertEqual([entry["name"] for entry in listed], ["wood.mtlx"])
        self.assertEqual((await self.managed("matlib"))["files"], 1)

        self.assertEqual((await self.root.delete(f"{LIBRARIES}/matlib")).status_code, 204)
        self.refused(await self.root.get(f"{LIBRARIES}/matlib/tree"), 404, "no_library")
        self.assertEqual(Added(self.added.path).names(), [])
        self.assertIn("wood.mtlx", self.fake.buckets["matlib"].keys)

        # Back again, with what was put there meanwhile.
        await self.write("oak.mtlx", library="matlib")
        self.refused(await self.root.post(LIBRARIES, json={"name": "matlib"}), 409, "exists")
        back = await self.root.post(LIBRARIES, json={"name": "matlib", "existing": True})
        self.assertEqual(back.status_code, 201, back.text)
        await self.libraries.scanned("matlib")
        self.assertEqual((await self.managed("matlib"))["files"], 2)

    async def test_a_bucket_thats_there_is_only_taken_when_its_meant(self) -> None:
        await self.store.request("PUT", "/theirs")
        self.fake.buckets["theirs"].events = "arn:fake:sqs::other:webhook"
        self.refused(await self.root.post(LIBRARIES, json={"name": "theirs"}), 409, "exists")
        self.assertFalse(self.fake.buckets["theirs"].versioning)
        taken = await self.root.post(LIBRARIES, json={"name": "theirs", "existing": True})
        self.assertEqual(taken.status_code, 201, taken.text)
        self.assertTrue(self.fake.buckets["theirs"].versioning)
        # Where it reported before, it still does.
        self.assertEqual(self.fake.buckets["theirs"].events, "arn:fake:sqs::other:webhook")

    async def test_what_is_refused(self) -> None:
        self.refused(await self.root.post(LIBRARIES, json={"name": "show"}), 409, "exists")
        self.refused(await self.root.post(LIBRARIES, json={"name": "Mat Lib"}), 400, "bad_name")
        self.refused(await self.root.post(LIBRARIES, json={"name": "join"}), 400, "bad_name")
        self.refused(await self.root.post(LIBRARIES, json={"name": "gone", "existing": True}), 404, "not_found")
        self.refused(await self.root.post(LIBRARIES, json={"name": "mat", "origin": "evil"}), 400, "bad_origin")
        self.assertNotIn("mat", self.fake.buckets)
        self.refused(await self.root.delete(f"{LIBRARIES}/show"), 409, "fixed")
        self.refused(await self.root.delete(f"{LIBRARIES}/nothing"), 404, "no_library")

    async def test_one_whose_bucket_went_is_listed_and_can_be_taken_off(self) -> None:
        self.added.add("gone")
        self.assertEqual((await self.managed("gone"))["state"], "missing")
        self.assertEqual((await self.root.delete(f"{LIBRARIES}/gone")).status_code, 204)
        self.assertEqual(self.added.names(), [])

    async def test_uploads_are_allowed_beside_what_is_there(self) -> None:
        self.assertIs((await self.managed("show"))["uploads"], False)
        theirs = (
            '<CORSConfiguration xmlns="http://s3.amazonaws.com/doc/2006-03-01/"><CORSRule><ID>a &amp; b</ID>'
            "<AllowedOrigin>https://other.test</AllowedOrigin><AllowedMethod>GET</AllowedMethod>"
            "<MaxAgeSeconds>60</MaxAgeSeconds></CORSRule></CORSConfiguration>"
        )
        self.fake.buckets["show"].cors = theirs.encode()
        for _ in range(2):
            self.assertEqual((await self.root.post(f"{SHOW}/allow-uploads", json={"origin": PAGE})).status_code, 204)
        self.assertIs((await self.managed("show"))["uploads"], True)
        now = self.fake.buckets["show"].cors.decode()
        self.assertEqual(now.count("<CORSRule>"), 2)
        for kept in ("<ID>a &amp; b</ID>", "https://other.test", "<MaxAgeSeconds>60<"):
            self.assertIn(kept, now)

    async def test_a_scan_is_for_who_runs_the_library(self) -> None:
        await self.write("Crate.usd")
        self.posts.clear()
        self.refused(await self.api.post(f"{SHOW}/scan"), 403, "not_allowed")
        self.assertEqual((await self.lead.post(f"{SHOW}/scan")).status_code, 202)
        await self.libraries.scanned("show")
        self.assertEqual(await self.names(), ["Crate.usd"])


class TheFile(unittest.TestCase):
    def test_one_that_isnt_one(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = Path(folder.name) / "libraries.json"
        for text in ("", "[]", "{}", '{"format": "usdcc-assetserver-libraries", "libraries": ["../x"]}'):
            path.write_text(text, encoding="utf-8")
            with self.assertRaises(BadAdded, msg=text):
                Added(path).add("show")
            self.assertEqual(path.read_text(encoding="utf-8"), text)

    def test_an_origin(self) -> None:
        for good in ("http://localhost:8443", "https://assets.studio.local", "http://[::1]:8443"):
            self.assertEqual(why_not_an_origin(good), "", good)
        for bad in ("", "*", "null", "assets.local", "https://a.b/", "https://a.b/x", "https://a b", "ftp://a"):
            self.assertTrue(why_not_an_origin(bad), bad)


if __name__ == "__main__":
    unittest.main()
