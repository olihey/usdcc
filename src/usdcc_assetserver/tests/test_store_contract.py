"""What a store must do (docs/in-progress/ASSET_SERVER.md §4.1), asked of the fake and of a real one.

The same tests twice: OnFake always runs, on the S3 store in memory of fake_store.py. OnStore
runs when the environment names a store (real_store.py), as CI does with RustFS in a container.
Each test makes a bucket of its own and removes it.
"""

from __future__ import annotations

import asyncio
import hashlib
import sys
import unittest
from datetime import UTC, datetime, timedelta
from pathlib import Path

import httpx

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))

from fake_store import FakeS3
from real_store import RealStore, needs_store

from usdcc_assetserver import store as stores
from usdcc_assetserver.sigv4 import Keys
from usdcc_assetserver.store import ANY, NEW, Conflict, Store, StoreError, StoreEvent

# A key with everything a path of an artist's has: a space, a plus, brackets, an umlaut.
KEY = "Props/My Crate/a+b (1) Größe.usd"


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


class Contract:
    """The tests. A subclass gives `store`, `bucket`, `plain` and the three methods below."""

    store: Store
    bucket: str
    # A client with no login: what an artist's machine is to the store.
    plain: httpx.AsyncClient
    posts: list[bytes]
    events: str
    has_events = True

    async def pass_seconds(self, seconds: float) -> None:
        raise NotImplementedError

    async def events_of(self, key: str, count: int) -> list[StoreEvent]:
        """The events of `key` so far, once there are `count` of them."""
        raise NotImplementedError

    async def upload(self, data: bytes, **signed: str) -> httpx.Response:
        upload = self.store.sign_put(self.bucket, KEY, sha256=sha256(data), **signed)
        return await self.plain.put(upload.url, headers=dict(upload.headers), content=data)

    # The server's own calls.

    async def test_a_library_keeps_versions_and_is_made_twice(self) -> None:
        self.assertTrue(await self.store.keeps_versions(self.bucket))
        self.assertEqual(await self.store.reports_to(self.bucket), self.events)
        # Again, and with nothing said of its events: it keeps what it had.
        await self.store.make_library(self.bucket)
        self.assertTrue(await self.store.keeps_versions(self.bucket))
        self.assertEqual(await self.store.reports_to(self.bucket), self.events)

    async def test_a_small_file_there_and_back(self) -> None:
        data = b'{"format": "usdcc-assetinfo"}'
        written = await self.store.put_small(self.bucket, KEY, data, metadata={"by": "Änna B"})
        self.assertTrue(written.etag.startswith('"') and written.etag.endswith('"'), written.etag)
        self.assertTrue(written.version)
        self.assertEqual(written.sha256, sha256(data))

        found = await self.store.head(self.bucket, KEY)
        assert found is not None
        self.assertEqual((found.size, found.etag, found.version), (len(data), written.etag, written.version))
        self.assertEqual(found.sha256, sha256(data))
        self.assertEqual(found.metadata.get("by"), "Änna B")
        self.assertGreater(found.modified, 0)

        read = await self.store.get_small(self.bucket, KEY)
        assert read is not None
        self.assertEqual(read[0], data)
        self.assertEqual(read[1].etag, written.etag)

    async def test_what_isnt_there(self) -> None:
        self.assertIsNone(await self.store.head(self.bucket, "nothing.usd"))
        self.assertIsNone(await self.store.get_small(self.bucket, "nothing.usd"))
        self.assertEqual(await self.store.versions(self.bucket, "nothing.usd"), [])
        with self.assertRaises(StoreError):
            await self.store.list_keys("usdcc-test-no-such-bucket")

    async def test_a_write_of_the_servers_holds_its_condition(self) -> None:
        first = await self.store.put_small(self.bucket, KEY, b"one", base=NEW)
        with self.assertRaises(Conflict):
            await self.store.put_small(self.bucket, KEY, b"two", base=NEW)
        second = await self.store.put_small(self.bucket, KEY, b"two", base=first.etag)
        with self.assertRaises(Conflict):
            await self.store.put_small(self.bucket, KEY, b"three", base=first.etag)
        with self.assertRaises(Conflict):
            await self.store.put_small(self.bucket, "gone.usd", b"three", base=first.etag)
        third = await self.store.put_small(self.bucket, KEY, b"three", base=ANY)
        self.assertEqual(len({first.etag, second.etag, third.etag}), 3)

    async def test_versions_a_delete_and_back(self) -> None:
        written = [await self.store.put_small(self.bucket, KEY, text) for text in (b"one", b"two", b"three")]
        versions = await self.store.versions(self.bucket, KEY)
        self.assertEqual([v.version for v in versions], [w.version for w in reversed(written)])
        self.assertEqual([v.latest for v in versions], [True, False, False])
        old = await self.store.get_small(self.bucket, KEY, version=written[0].version)
        assert old is not None
        self.assertEqual(old[0], b"one")

        # A delete leaves a marker, and the versions under it.
        removed = await self.store.delete(self.bucket, KEY)
        self.assertTrue(removed.marker)
        self.assertIsNone(await self.store.head(self.bucket, KEY))
        versions = await self.store.versions(self.bucket, KEY)
        self.assertEqual(len(versions), 4)
        self.assertTrue(versions[0].delete_marker)
        self.assertEqual(versions[0].version, removed.version)
        self.assertEqual((await self.store.list_keys(self.bucket)).objects, [])

        # The marker removed: the file is back.
        gone = await self.store.delete(self.bucket, KEY, version=removed.version)
        self.assertFalse(gone.marker)
        back = await self.store.head(self.bucket, KEY)
        assert back is not None
        self.assertEqual(back.version, written[2].version)

        # One version removed for good.
        await self.store.delete(self.bucket, KEY, version=written[1].version)
        left = [v.version for v in await self.store.versions(self.bucket, KEY)]
        self.assertEqual(left, [written[2].version, written[0].version])
        self.assertIsNone(await self.store.get_small(self.bucket, KEY, version=written[1].version))

    async def test_a_listing_in_pages(self) -> None:
        names = [f"Textures/wood_{i:02d}.png" for i in range(25)]
        for name in reversed(names):
            await self.store.put_small(self.bucket, name, name.encode())
        await self.store.put_small(self.bucket, "Props/Crate.usd", b"crate")

        seen: list[str] = []
        after = ""
        pages = 0
        while True:
            page = await self.store.list_keys(self.bucket, prefix="Textures/", after=after, limit=10)
            seen += [found.key for found in page.objects]
            pages += 1
            after = page.next
            if not after:
                break
        self.assertEqual(seen, names)
        self.assertEqual(pages, 3)

        everything = await self.store.list_keys(self.bucket)
        self.assertEqual(len(everything.objects), 26)
        first = everything.objects[0]
        self.assertEqual((first.key, first.size), ("Props/Crate.usd", 5))
        self.assertTrue(first.etag.startswith('"'))
        self.assertGreater(first.modified, 0)

    async def test_a_copy_inside_the_store(self) -> None:
        one = await self.store.put_small(self.bucket, KEY, b"one")
        await self.store.put_small(self.bucket, KEY, b"two")
        copied = await self.store.copy(self.bucket, KEY, "Moved/Crate.usd")
        self.assertTrue(copied.version)
        read = await self.store.get_small(self.bucket, "Moved/Crate.usd")
        assert read is not None
        self.assertEqual(read[0], b"two")
        await self.store.copy(self.bucket, KEY, "Moved/Older.usd", source_version=one.version)
        read = await self.store.get_small(self.bucket, "Moved/Older.usd")
        assert read is not None
        self.assertEqual(read[0], b"one")
        with self.assertRaises(StoreError):
            await self.store.copy(self.bucket, "nothing.usd", "Moved/Nothing.usd")

    # Signed URLs, used with no login.

    async def test_a_signed_url_reads_one_file(self) -> None:
        data = bytes(range(256)) * 4
        one = await self.store.put_small(self.bucket, KEY, data)
        await self.store.put_small(self.bucket, KEY, b"newer")

        newest = await self.plain.get(self.store.sign_get(self.bucket, KEY))
        self.assertEqual((newest.status_code, newest.content), (200, b"newer"))
        older = await self.plain.get(self.store.sign_get(self.bucket, KEY, version=one.version))
        self.assertEqual((older.status_code, older.content), (200, data))
        self.assertEqual(stores.quoted(older.headers["etag"]), one.etag)

        part = await self.plain.get(
            self.store.sign_get(self.bucket, KEY, version=one.version), headers={"Range": "bytes=10-19"}
        )
        self.assertEqual((part.status_code, part.content), (206, data[10:20]))

        # For that key only, and for reading only.
        url = self.store.sign_get(self.bucket, KEY)
        elsewhere = await self.plain.get(url.replace("a%2Bb", "a%2Bc"))
        self.assertEqual(elsewhere.status_code, 403)
        written = await self.plain.put(url, content=b"x")
        self.assertEqual(written.status_code, 403)
        unsigned = await self.plain.get(url.split("?")[0])
        self.assertEqual(unsigned.status_code, 403)

    async def test_a_signed_url_runs_out(self) -> None:
        await self.store.put_small(self.bucket, KEY, b"one")
        url = self.store.sign_get(self.bucket, KEY, expires=2)
        self.assertEqual((await self.plain.get(url)).status_code, 200)
        await self.pass_seconds(4)
        self.assertEqual((await self.plain.get(url)).status_code, 403)

    async def test_an_upload_with_its_hash_condition_and_user(self) -> None:
        data = b"#usda 1.0\n"
        answered = await self.upload(data, base=NEW, by="anna")
        self.assertEqual(answered.status_code, 200, answered.text)
        found = await self.store.head(self.bucket, KEY)
        assert found is not None
        self.assertEqual(stores.quoted(answered.headers["etag"]), found.etag)
        self.assertEqual(answered.headers.get("x-amz-version-id"), found.version)
        self.assertEqual(found.sha256, sha256(data))
        self.assertEqual(found.metadata.get("by"), "anna")

        # A file is there now: "only if there's none" is refused, and so is an old base.
        self.assertEqual((await self.upload(b"other", base=NEW)).status_code, 412)
        newer = await self.upload(b"newer", base=found.etag, by="ben")
        self.assertEqual(newer.status_code, 200, newer.text)
        self.assertEqual((await self.upload(b"late", base=found.etag)).status_code, 412)
        read = await self.store.get_small(self.bucket, KEY)
        assert read is not None
        self.assertEqual(read[0], b"newer")

    async def test_an_upload_cant_drop_or_change_what_was_signed(self) -> None:
        first = await self.store.put_small(self.bucket, KEY, b"one")
        data = b"two"
        upload = self.store.sign_put(self.bucket, KEY, sha256=sha256(data), base=first.etag, by="anna")
        for name in ("if-match", "x-amz-checksum-sha256", "x-amz-meta-by"):
            without = {n: v for n, v in upload.headers.items() if n != name}
            answered = await self.plain.put(upload.url, headers=without, content=data)
            self.assertEqual(answered.status_code, 403, f"without {name}")
        changed = {**upload.headers, "if-match": "*"}
        self.assertEqual((await self.plain.put(upload.url, headers=changed, content=data)).status_code, 403)
        changed = {**upload.headers, "x-amz-meta-by": "ben"}
        self.assertEqual((await self.plain.put(upload.url, headers=changed, content=data)).status_code, 403)

        # Other content than was promised: refused, and nothing stored.
        other = await self.plain.put(upload.url, headers=dict(upload.headers), content=b"not two")
        self.assertEqual(other.status_code, 400)
        found = await self.store.head(self.bucket, KEY)
        assert found is not None
        self.assertEqual(found.etag, first.etag)

        # As signed, it's taken.
        taken = await self.plain.put(upload.url, headers=dict(upload.headers), content=data)
        self.assertEqual(taken.status_code, 200)

    async def test_a_page_may_upload_once_its_allowed(self) -> None:
        """docs/done/ASSET_SERVER_WEB.md §5.2. What the browser does with the answer is the page's own test."""
        self.assertTrue(await self.store.has_bucket(self.bucket))
        self.assertFalse(await self.store.has_bucket(self.bucket + "-no"))
        page, other = "https://assets.studio.test:8443", "https://other.test"
        self.assertFalse(await self.store.takes_uploads_from(self.bucket, page))
        await self.store.allow_uploads(self.bucket, page)
        await self.store.allow_uploads(self.bucket, page)
        self.assertTrue(await self.store.takes_uploads_from(self.bucket, page))
        self.assertFalse(await self.store.takes_uploads_from(self.bucket, other))
        # A second page beside the first.
        await self.store.allow_uploads(self.bucket, other)
        for origin in (page, other):
            self.assertTrue(await self.store.takes_uploads_from(self.bucket, origin), origin)

    async def test_a_download_is_saved_under_its_name(self) -> None:
        await self.store.put_small(self.bucket, "a/b.usda", b"#usda 1.0\n")
        got = await self.plain.get(self.store.sign_get(self.bucket, "a/b.usda", download="My é.usda"))
        self.assertEqual((got.status_code, got.content), (200, b"#usda 1.0\n"))
        self.assertEqual(got.headers["content-disposition"], "attachment; filename*=UTF-8''My%20%C3%A9.usda")

    async def test_sixteen_uploads_on_one_base_and_one_wins(self) -> None:
        first = await self.store.put_small(self.bucket, KEY, b"base")
        contents = [f"writer {i}".encode() for i in range(16)]
        answers = await asyncio.gather(*(self.upload(data, base=first.etag) for data in contents))
        codes = sorted(answer.status_code for answer in answers)
        self.assertEqual(codes, [200] + [412] * 15)
        read = await self.store.get_small(self.bucket, KEY)
        assert read is not None
        self.assertEqual(read[0], contents[[answer.status_code for answer in answers].index(200)])
        self.assertEqual(len(await self.store.versions(self.bucket, KEY)), 2)

    # The store's events.

    async def test_every_write_and_delete_is_reported(self) -> None:
        if not self.has_events:
            self.skipTest("no webhook of the store's is named")
        data = b"#usda 1.0\n"
        answered = await self.upload(data, base=NEW, by="anna")
        self.assertEqual(answered.status_code, 200, answered.text)
        await self.store.delete(self.bucket, KEY)

        put, removed = await self.events_of(KEY, 2)
        self.assertEqual((put.bucket, put.key, put.kind), (self.bucket, KEY, "put"))
        self.assertEqual(put.size, len(data))
        self.assertEqual(put.etag, stores.quoted(answered.headers["etag"]))
        self.assertEqual(put.version, answered.headers.get("x-amz-version-id"))
        # With the post itself when one fails: where a store puts these is the store's own.
        self.assertEqual(put.metadata.get("by"), "anna", self.posts)
        self.assertEqual(put.sha256, sha256(data), self.posts)
        self.assertTrue(put.by)
        self.assertTrue(put.sequencer)
        self.assertEqual((removed.key, removed.kind), (KEY, "delete"))
        self.assertTrue(removed.version)
        self.assertNotEqual(removed.version, put.version)

        # What the server writes itself is reported too: it tells its own by the metadata.
        await self.store.put_small(self.bucket, ".asset_info/assets.json", b"{}", metadata={"origin": "server"})
        (own,) = await self.events_of(".asset_info/assets.json", 1)
        self.assertEqual(own.metadata.get("origin"), "server")


class OnFake(Contract, unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self) -> None:
        self.now = datetime(2026, 12, 11, 10, 15, tzinfo=UTC)
        self.posts: list[bytes] = []
        keys = Keys("fake-access-key", "fake-secret-key")
        self.fake = FakeS3(keys, clock=lambda: self.now, on_event=self.posts.append)
        self.client = httpx.AsyncClient(transport=self.fake.transport())
        self.plain = httpx.AsyncClient(transport=self.fake.transport())
        self.store = Store("http://store.test:9000", keys, client=self.client, clock=lambda: self.now)
        self.bucket = "show"
        self.events = "arn:fake:sqs::primary:webhook"
        await self.store.make_library(self.bucket, events=self.events)

    async def asyncTearDown(self) -> None:
        await self.client.aclose()
        await self.plain.aclose()

    async def pass_seconds(self, seconds: float) -> None:
        self.now += timedelta(seconds=seconds)

    async def events_of(self, key: str, count: int) -> list[StoreEvent]:
        events = [event for post in self.posts for event in stores.parse_events(post) if event.key == key]
        self.assertEqual(len(events), count)
        return events

    async def test_a_bucket_with_no_webhook_reports_nothing(self) -> None:
        await self.store.make_library("quiet")
        await self.store.put_small("quiet", "a.usd", b"a")
        self.assertEqual([e for post in self.posts for e in stores.parse_events(post) if e.bucket == "quiet"], [])

    async def test_the_fake_refuses_a_login_with_a_signed_url(self) -> None:
        await self.store.put_small(self.bucket, KEY, b"one")
        url = self.store.sign_get(self.bucket, KEY)
        answered = await self.plain.get(url, headers={"Authorization": "Bearer a-users-token"})
        self.assertEqual(answered.status_code, 400)


class Addresses(unittest.IsolatedAsyncioTestCase):
    """What a signed URL names, which needs no store at all."""

    def setUp(self) -> None:
        self.keys = Keys("access", "secret")

    async def test_urls_name_the_public_address_and_requests_go_to_the_other(self) -> None:
        fake = FakeS3(self.keys)
        client = httpx.AsyncClient(transport=fake.transport())
        store = Store("http://127.0.0.1:9000", self.keys, public_url="https://store.studio.local/", client=client)
        await store.make_library("show")
        self.assertEqual(fake.requests[0].url.host, "127.0.0.1")
        self.assertTrue(store.sign_get("show", "a.usd").startswith("https://store.studio.local/show/a.usd?"))
        upload = store.sign_put("show", "a.usd", sha256=sha256(b"a"), base=NEW, by="anna")
        self.assertTrue(upload.url.startswith("https://store.studio.local/show/a.usd?"))
        self.assertEqual(
            dict(upload.headers),
            {
                "x-amz-checksum-sha256": stores.sha256_to_header(sha256(b"a")),
                "if-none-match": "*",
                "x-amz-meta-by": "anna",
            },
        )
        await client.aclose()

    def test_an_address_with_a_path_is_refused(self) -> None:
        for address in ("https://studio.local/store", "store.studio.local:9000", "ftp://store", "https://a:b@store"):
            with self.assertRaises(ValueError, msg=address):
                Store(address, self.keys)
        with self.assertRaises(ValueError):
            Store("http://127.0.0.1:9000", self.keys, public_url="https://studio.local/store")

    def test_a_hash_is_64_hex_digits(self) -> None:
        store = Store("http://127.0.0.1:9000", self.keys)
        for wrong in ("", "abc", sha256(b"a").upper(), sha256(b"a") + "0"):
            with self.assertRaises(ValueError, msg=wrong):
                store.sign_put("show", "a.usd", sha256=wrong)

    async def test_a_store_that_doesnt_answer(self) -> None:
        def refuse(request: httpx.Request) -> httpx.Response:
            raise httpx.ConnectError("refused", request=request)

        client = httpx.AsyncClient(transport=httpx.MockTransport(refuse))
        store = Store("http://127.0.0.1:9000", self.keys, client=client)
        with self.assertRaises(StoreError) as raised:
            await store.head("show", "a.usd")
        self.assertEqual((raised.exception.status, raised.exception.code), (0, "Unreachable"))
        await client.aclose()


class Events(unittest.TestCase):
    """A store's post, read."""

    def test_s3s_own_shape(self) -> None:
        # As AWS documents a record: no "s3:" before the name, the key escaped as in a form.
        post = """{"Records": [{
            "eventVersion": "2.1", "eventSource": "aws:s3", "eventTime": "2026-12-06T14:03:11.000Z",
            "eventName": "ObjectCreated:Put", "userIdentity": {"principalId": "AWS:AIDAEXAMPLE"},
            "s3": {"bucket": {"name": "show"},
                   "object": {"key": "Props/My+Crate/Gr%C3%B6%C3%9Fe.usd", "size": 48211,
                              "eTag": "9f2c0a", "versionId": "23c2aa8b", "sequencer": "0A1B2C"}}}]}"""
        (event,) = stores.parse_events(post)
        self.assertEqual((event.bucket, event.key, event.kind), ("show", "Props/My Crate/Größe.usd", "put"))
        self.assertEqual((event.size, event.etag, event.version), (48211, '"9f2c0a"', "23c2aa8b"))
        self.assertEqual((event.by, event.sequencer), ("AWS:AIDAEXAMPLE", "0A1B2C"))
        self.assertEqual(datetime.fromtimestamp(event.time, UTC), datetime(2026, 12, 6, 14, 3, 11, tzinfo=UTC))
        self.assertEqual((event.sha256, dict(event.metadata)), ("", {}))

    def test_rustfs_shape(self) -> None:
        # A post of RustFS 1.0.7, cut down: a user's metadata under its bare name, the hash
        # among the request's headers, the ETag without its quotes.
        post = """{"EventName": "s3:ObjectCreated:Put", "Key": "show/Props/My Crate/a+b.usd", "Records": [{
            "eventVersion": "2.1", "eventSource": "rustfs:s3", "eventTime": "2026-12-11T11:38:38.722Z",
            "eventName": "s3:ObjectCreated:Put", "userIdentity": {"principalId": "the-servers-key"},
            "requestParameters": {"x-amz-checksum-sha256": "KPhPcF2rXcbVuq7o7pTlm5O3G81wjASMcQZueolW4tE=",
                                  "if-none-match": "*", "x-amz-meta-by": "anna", "content-length": "10"},
            "s3": {"bucket": {"name": "show"},
                   "object": {"key": "Props%2FMy+Crate%2Fa%2Bb.usd", "size": 10,
                              "eTag": "eb673af63a429fc1f79e206127e42116",
                              "contentType": "application/octet-stream",
                              "userMetadata": {"content-type": "application/octet-stream", "by": "%C3%84nna"},
                              "versionId": "cc503dce", "sequencer": "18F0301526A30BB6"}}}]}"""
        (event,) = stores.parse_events(post)
        self.assertEqual((event.key, event.kind, event.size), ("Props/My Crate/a+b.usd", "put", 10))
        self.assertEqual(event.etag, '"eb673af63a429fc1f79e206127e42116"')
        self.assertEqual(dict(event.metadata), {"by": "Änna"})
        self.assertEqual(event.sha256, sha256(b"#usda 1.0\n"))

    def test_a_delete_has_no_hash_whatever_its_request_said(self) -> None:
        post = """{"Records": [{"eventName": "s3:ObjectRemoved:Delete",
            "requestParameters": {"x-amz-checksum-sha256": "KPhPcF2rXcbVuq7o7pTlm5O3G81wjASMcQZueolW4tE="},
            "s3": {"bucket": {"name": "show"}, "object": {"key": "a.usd", "versionId": "1"}}}]}"""
        (event,) = stores.parse_events(post)
        self.assertEqual((event.kind, event.sha256), ("delete", ""))

    def test_a_store_that_keeps_the_headers_name(self) -> None:
        post = """{"Records": [{"eventName": "s3:ObjectCreated:Put",
            "s3": {"bucket": {"name": "show"}, "object": {"key": "a.usd", "userMetadata": {
                "X-Amz-Meta-By": "ben", "x-amz-checksum-sha256": "KPhPcF2rXcbVuq7o7pTlm5O3G81wjASMcQZueolW4tE=",
                "Content-Type": "model/vnd.usda"}}}}]}"""
        (event,) = stores.parse_events(post)
        self.assertEqual(dict(event.metadata), {"by": "ben"})
        self.assertEqual(event.sha256, sha256(b"#usda 1.0\n"))

    def test_what_isnt_a_write_or_a_delete_is_left_out(self) -> None:
        post = """{"Records": [
            {"eventName": "s3:ObjectAccessed:Get", "s3": {"bucket": {"name": "show"}, "object": {"key": "a.usd"}}},
            {"eventName": "s3:ObjectRemoved:Delete", "s3": {"bucket": {"name": "show"}, "object": {"key": "a.usd"}}},
            {"eventName": "s3:ObjectCreated:Put", "s3": {"bucket": {}, "object": {"key": "a.usd"}}},
            "not a record"]}"""
        self.assertEqual([(e.key, e.kind) for e in stores.parse_events(post)], [("a.usd", "delete")])

    def test_a_post_that_isnt_one(self) -> None:
        for body in ("", "not json", "[]", '{"Records": 1}', "{}"):
            with self.assertRaises(ValueError, msg=body):
                stores.parse_events(body)


# RealStore first: its pass_seconds() and events_of() are the ones meant.
@needs_store
class OnStore(RealStore, Contract):
    pass


if __name__ == "__main__":
    unittest.main()
