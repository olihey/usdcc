"""An S3 store in memory, for the tests that have no store (docs/in-progress/ASSET_SERVER_IMPLEMENTATION.md §5.1).

It answers HTTP requests as a store does, behind httpx's own transport for tests, so the
server's real Store is what talks to it: signatures are checked, conditions and hashes obeyed,
versions kept, and events handed to a function. test_store_contract.py runs the same tests on
this and on a real store, which is what keeps it honest.

Only what the server uses of S3. A request it doesn't know is a 501.
"""

from __future__ import annotations

import base64
import hashlib
import json
from collections.abc import Callable
from dataclasses import dataclass, field
from datetime import UTC, datetime, timedelta
from urllib.parse import parse_qsl, quote_plus, unquote
from xml.etree import ElementTree
from xml.sax.saxutils import escape

import httpx

from usdcc_assetserver import sigv4

XMLNS = 'xmlns="http://s3.amazonaws.com/doc/2006-03-01/"'
META = "x-amz-meta-"


@dataclass
class Version:
    id: str
    data: bytes = b""
    modified: datetime = field(default_factory=lambda: datetime.now(UTC))
    metadata: dict[str, str] = field(default_factory=dict)
    sha256: str = ""  # as the header has it, base64; empty when none was sent
    marker: bool = False

    @property
    def etag(self) -> str:
        # Not for security: an S3 ETag of one upload is the content's MD5 (docs/in-progress/ASSET_SERVER.md §2.2).
        return '"' + hashlib.md5(self.data, usedforsecurity=False).hexdigest() + '"'


@dataclass
class Bucket:
    versioning: bool = False
    events: str = ""  # where its changes are reported to; empty for nowhere
    cors: bytes = b""  # the document of what pages may send to it; empty for none
    keys: dict[str, list[Version]] = field(default_factory=dict)  # each key's versions, the newest last


def _iso(time: datetime) -> str:
    return time.astimezone(UTC).strftime("%Y-%m-%dT%H:%M:%S.000Z")


def _http_date(time: datetime) -> str:
    return time.astimezone(UTC).strftime("%a, %d %b %Y %H:%M:%S GMT")


def _error(status: int, code: str, message: str = "") -> httpx.Response:
    body = (
        f'<?xml version="1.0" encoding="UTF-8"?><Error><Code>{code}</Code><Message>{escape(message)}</Message></Error>'
    )
    return httpx.Response(status, headers={"content-type": "application/xml"}, content=body.encode())


def _xml(body: str) -> httpx.Response:
    return httpx.Response(
        200,
        headers={"content-type": "application/xml"},
        content=('<?xml version="1.0" encoding="UTF-8"?>' + body).encode(),
    )


class FakeS3:
    """One store. `on_event` gets each post a store would make: S3's event format, as bytes."""

    def __init__(
        self,
        keys: sigv4.Keys,
        *,
        clock: Callable[[], datetime] | None = None,
        on_event: Callable[[bytes], None] | None = None,
    ) -> None:
        self.keys = keys
        self.clock = clock or (lambda: datetime.now(UTC))
        self.on_event = on_event
        self.buckets: dict[str, Bucket] = {}
        self.requests: list[httpx.Request] = []
        # A test sets it: the store answers every request as one that's broken does.
        self.broken = False
        self._versions = 0
        self._sequence = 0

    def transport(self) -> httpx.MockTransport:
        return httpx.MockTransport(self.handle)

    def handle(self, request: httpx.Request) -> httpx.Response:
        self.requests.append(request)
        if self.broken:
            return _error(500, "InternalError", "We encountered an internal error, please try again.")
        raw_path, _, raw_query = request.url.raw_path.decode().partition("?")
        path = unquote(raw_path)
        if request.method == "OPTIONS":
            return self._preflight(request, path)
        query = parse_qsl(raw_query, keep_blank_values=True)
        refused = self._refused(request, path, query)
        if refused is not None:
            return refused
        bucket_name, _, key = path.lstrip("/").partition("/")
        params = {name: value for name, value in query if not name.startswith("X-Amz-")}
        if not bucket_name:
            return _error(501, "NotImplemented", "the fake has no listing of buckets")
        if not key:
            return self._bucket_call(request, bucket_name, params)
        bucket = self.buckets.get(bucket_name)
        if bucket is None:
            return _error(404, "NoSuchBucket", bucket_name)
        if request.method in ("GET", "HEAD"):
            return self._read(request, bucket, key, params)
        if request.method == "PUT":
            if "x-amz-copy-source" in request.headers:
                return self._copy(request, bucket_name, bucket, key)
            return self._write(request, bucket_name, bucket, key)
        if request.method == "DELETE":
            return self._delete(bucket_name, bucket, key, params)
        return _error(501, "NotImplemented", request.method)

    def _preflight(self, request: httpx.Request, path: str) -> httpx.Response:
        """What a browser asks before it sends a page's upload, with no login."""
        bucket = self.buckets.get(path.lstrip("/").partition("/")[0])
        if bucket is None or not bucket.cors:
            # As RustFS 1.0.7: an answer that allows nothing.
            return httpx.Response(200)
        wanted = {name.strip() for name in request.headers["access-control-request-headers"].split(",")}
        root = ElementTree.fromstring(bucket.cors)  # noqa: S314
        for rule in root:
            said: dict[str, set[str]] = {}
            for part in rule:
                said.setdefault(part.tag.rsplit("}", 1)[-1], set()).add(part.text or "")
            if (
                request.headers["origin"] in said.get("AllowedOrigin", ())
                and request.headers["access-control-request-method"] in said.get("AllowedMethod", ())
                and wanted <= said.get("AllowedHeader", set())
            ):
                return httpx.Response(200, headers={"access-control-allow-origin": request.headers["origin"]})
        return _error(403, "AccessForbidden")

    # Who's asking.

    def _refused(self, request: httpx.Request, path: str, query: list[tuple[str, str]]) -> httpx.Response | None:
        given = dict(query)
        if "X-Amz-Signature" in given:
            return self._refused_url(request, path, query, given)
        authorization = request.headers.get("authorization", "")
        if not authorization.startswith(sigv4.ALGORITHM + " "):
            return _error(403, "AccessDenied", "no signature")
        fields = dict(part.strip().split("=", 1) for part in authorization[len(sigv4.ALGORITHM) :].split(","))
        if fields.get("Credential", "").split("/")[0] != self.keys.access_key:
            return _error(403, "InvalidAccessKeyId")
        payload = request.headers.get("x-amz-content-sha256", "")
        if payload != sigv4.UNSIGNED_PAYLOAD and payload != hashlib.sha256(request.content).hexdigest():
            return _error(400, "XAmzContentSHA256Mismatch")
        names = fields.get("SignedHeaders", "").split(";")
        if any(name not in request.headers for name in names):
            return _error(403, "SignatureDoesNotMatch", "a signed header is missing")
        headers = {name: request.headers[name] for name in names}
        date = request.headers.get("x-amz-date", "")
        if sigv4.signature(self.keys, request.method, path, query, headers, payload, date) != fields.get("Signature"):
            return _error(403, "SignatureDoesNotMatch")
        return None

    def _refused_url(
        self, request: httpx.Request, path: str, query: list[tuple[str, str]], given: dict[str, str]
    ) -> httpx.Response | None:
        if "authorization" in request.headers:
            return _error(400, "InvalidArgument", "a signed URL and an Authorization header: only one is allowed")
        if given.get("X-Amz-Credential", "").split("/")[0] != self.keys.access_key:
            return _error(403, "InvalidAccessKeyId")
        date = given.get("X-Amz-Date", "")
        try:
            made = datetime.strptime(date, "%Y%m%dT%H%M%SZ").replace(tzinfo=UTC)
            lasts = timedelta(seconds=int(given.get("X-Amz-Expires", "0")))
        except ValueError:
            return _error(403, "AccessDenied", "the URL's date isn't one")
        if self.clock() > made + lasts:
            return _error(403, "AccessDenied", "Request has expired")
        names = given.get("X-Amz-SignedHeaders", "").split(";")
        if any(name not in request.headers for name in names):
            return _error(403, "SignatureDoesNotMatch", "a signed header is missing")
        headers = {name: request.headers[name] for name in names}
        unsigned = [(name, value) for name, value in query if name != "X-Amz-Signature"]
        expected = sigv4.signature(self.keys, request.method, path, unsigned, headers, sigv4.UNSIGNED_PAYLOAD, date)
        if expected != given["X-Amz-Signature"]:
            return _error(403, "SignatureDoesNotMatch")
        return None

    # A bucket.

    def _bucket_call(self, request: httpx.Request, name: str, params: dict[str, str]) -> httpx.Response:
        bucket = self.buckets.get(name)
        if request.method == "PUT" and not params:
            if bucket is not None:
                return _error(409, "BucketAlreadyOwnedByYou", name)
            self.buckets[name] = Bucket()
            return httpx.Response(200)
        if bucket is None:
            return _error(404, "NoSuchBucket", name)
        if request.method == "HEAD":
            return httpx.Response(200)
        if request.method == "DELETE" and not params:
            if bucket.keys:
                return _error(409, "BucketNotEmpty", name)
            del self.buckets[name]
            return httpx.Response(204)
        if "versioning" in params:
            if request.method == "PUT":
                bucket.versioning = b"<Status>Enabled</Status>" in request.content
                return httpx.Response(200)
            status = "<Status>Enabled</Status>" if bucket.versioning else ""
            return _xml(f"<VersioningConfiguration {XMLNS}>{status}</VersioningConfiguration>")
        if "cors" in params:
            if request.method == "PUT":
                digest = base64.b64encode(hashlib.md5(request.content, usedforsecurity=False).digest()).decode()
                if request.headers.get("content-md5") != digest:
                    return _error(400, "InvalidDigest")
                bucket.cors = request.content
                return httpx.Response(200)
            if not bucket.cors:
                return _error(404, "NoSuchCORSConfiguration", name)
            return httpx.Response(200, headers={"content-type": "application/xml"}, content=bucket.cors)
        if "notification" in params and request.method == "PUT":
            # The store's own answers and requests in a test, nothing from outside.
            root = ElementTree.fromstring(request.content)  # noqa: S314
            queues = [node.text or "" for node in root.iter() if node.tag.endswith("Queue")]
            bucket.events = queues[0] if queues else ""
            return httpx.Response(200)
        if "notification" in params:
            queue = ""
            if bucket.events:
                queue = (
                    f"<QueueConfiguration><Id>Config</Id><Queue>{bucket.events}</Queue>"
                    "<Event>s3:ObjectCreated:*</Event><Event>s3:ObjectRemoved:*</Event></QueueConfiguration>"
                )
            return _xml(f"<NotificationConfiguration {XMLNS}>{queue}</NotificationConfiguration>")
        if request.method == "GET" and "versions" in params:
            return self._list_versions(name, bucket, params)
        if request.method == "GET" and params.get("list-type") == "2":
            return self._list(name, bucket, params)
        return _error(501, "NotImplemented", f"{request.method} {sorted(params)}")

    def _list(self, name: str, bucket: Bucket, params: dict[str, str]) -> httpx.Response:
        prefix = params.get("prefix", "")
        after = params.get("continuation-token") or params.get("start-after", "")
        limit = int(params.get("max-keys", "1000"))
        live = sorted(
            (key, versions[-1])
            for key, versions in bucket.keys.items()
            if versions and not versions[-1].marker and key.startswith(prefix) and key > after
        )
        page = live[:limit]
        truncated = len(live) > limit
        contents = "".join(
            f"<Contents><Key>{escape(key)}</Key><LastModified>{_iso(version.modified)}</LastModified>"
            f"<ETag>{escape(version.etag)}</ETag><Size>{len(version.data)}</Size></Contents>"
            for key, version in page
        )
        more = f"<NextContinuationToken>{escape(page[-1][0])}</NextContinuationToken>" if truncated else ""
        return _xml(
            f"<ListBucketResult {XMLNS}><Name>{name}</Name><Prefix>{escape(prefix)}</Prefix>"
            f"<KeyCount>{len(page)}</KeyCount><MaxKeys>{limit}</MaxKeys>"
            f"<IsTruncated>{str(truncated).lower()}</IsTruncated>{more}{contents}</ListBucketResult>"
        )

    def _list_versions(self, name: str, bucket: Bucket, params: dict[str, str]) -> httpx.Response:
        prefix = params.get("prefix", "")
        limit = int(params.get("max-keys", "1000"))
        rows = [
            (key, version, version is versions[-1])
            for key, versions in sorted(bucket.keys.items())
            if key.startswith(prefix)
            for version in reversed(versions)
        ]
        key_marker, version_marker = params.get("key-marker", ""), params.get("version-id-marker", "")
        if key_marker:
            at = next(
                (i for i, (key, version, _) in enumerate(rows) if key == key_marker and version.id == version_marker),
                -1,
            )
            rows = rows[at + 1 :] if at >= 0 else [row for row in rows if row[0] > key_marker]
        page, truncated = rows[:limit], len(rows) > limit
        body = ""
        for key, version, latest in page:
            common = (
                f"<Key>{escape(key)}</Key><VersionId>{version.id}</VersionId>"
                f"<IsLatest>{str(latest).lower()}</IsLatest><LastModified>{_iso(version.modified)}</LastModified>"
            )
            if version.marker:
                body += f"<DeleteMarker>{common}</DeleteMarker>"
            else:
                body += (
                    f"<Version>{common}<ETag>{escape(version.etag)}</ETag><Size>{len(version.data)}</Size></Version>"
                )
        more = ""
        if truncated:
            more = (
                f"<NextKeyMarker>{escape(page[-1][0])}</NextKeyMarker>"
                f"<NextVersionIdMarker>{page[-1][1].id}</NextVersionIdMarker>"
            )
        return _xml(
            f"<ListVersionsResult {XMLNS}><Name>{name}</Name><Prefix>{escape(prefix)}</Prefix>"
            f"<IsTruncated>{str(truncated).lower()}</IsTruncated>{more}{body}</ListVersionsResult>"
        )

    # A key.

    def _next_version(self, bucket: Bucket) -> str:
        if not bucket.versioning:
            return "null"
        self._versions += 1
        return f"v{self._versions:08d}"

    @staticmethod
    def _latest(bucket: Bucket, key: str) -> Version | None:
        versions = bucket.keys.get(key)
        return versions[-1] if versions and not versions[-1].marker else None

    def _read(self, request: httpx.Request, bucket: Bucket, key: str, params: dict[str, str]) -> httpx.Response:
        versions = bucket.keys.get(key, [])
        wanted = params.get("versionId")
        version = (
            next((v for v in versions if v.id == wanted), None) if wanted else (versions[-1] if versions else None)
        )
        head = request.method == "HEAD"
        if version is None:
            return httpx.Response(404) if head else _error(404, "NoSuchVersion" if wanted else "NoSuchKey", key)
        if version.marker:
            marked = {"x-amz-delete-marker": "true", "x-amz-version-id": version.id}
            if wanted:
                return httpx.Response(405, headers=marked)
            return httpx.Response(404, headers=marked) if head else _error(404, "NoSuchKey", key)
        headers = {
            "etag": version.etag,
            "last-modified": _http_date(version.modified),
            "accept-ranges": "bytes",
            **{META + name: value for name, value in version.metadata.items()},
        }
        if "response-content-disposition" in params:
            headers["content-disposition"] = params["response-content-disposition"]
        if bucket.versioning:
            headers["x-amz-version-id"] = version.id
        if version.sha256 and request.headers.get("x-amz-checksum-mode", "").upper() == "ENABLED":
            headers["x-amz-checksum-sha256"] = version.sha256
        if request.headers.get("if-none-match") == version.etag:
            return httpx.Response(304, headers=headers)
        data, status = version.data, 200
        ranged = request.headers.get("range", "")
        if ranged.startswith("bytes="):
            first, _, last = ranged[len("bytes=") :].partition("-")
            start = int(first or 0)
            end = min(int(last), len(data) - 1) if last else len(data) - 1
            if start > end:
                return _error(416, "InvalidRange")
            headers["content-range"] = f"bytes {start}-{end}/{len(data)}"
            data, status = data[start : end + 1], 206
        if head:
            return httpx.Response(status, headers={**headers, "content-length": str(len(data))})
        return httpx.Response(status, headers=headers, content=data)

    def _write(self, request: httpx.Request, name: str, bucket: Bucket, key: str) -> httpx.Response:
        latest = self._latest(bucket, key)
        if request.headers.get("if-none-match") == "*" and latest is not None:
            return _error(412, "PreconditionFailed", "At least one of the pre-conditions you specified did not hold")
        expected = request.headers.get("if-match")
        if expected is not None:
            if latest is None:
                return _error(404, "NoSuchKey", key)
            if expected not in ("*", latest.etag):
                return _error(
                    412, "PreconditionFailed", "At least one of the pre-conditions you specified did not hold"
                )
        checksum = request.headers.get("x-amz-checksum-sha256", "")
        if checksum and checksum != base64.b64encode(hashlib.sha256(request.content).digest()).decode():
            return _error(400, "BadDigest", "The SHA256 you specified did not match the calculated checksum")
        version = Version(
            id=self._next_version(bucket),
            data=request.content,
            modified=self.clock(),
            metadata={n[len(META) :]: v for n, v in request.headers.items() if n.startswith(META)},
            sha256=checksum,
        )
        self._store(bucket, key, version)
        self._report(name, bucket, key, version, "s3:ObjectCreated:Put", request)
        headers = {"etag": version.etag}
        if bucket.versioning:
            headers["x-amz-version-id"] = version.id
        if checksum:
            headers["x-amz-checksum-sha256"] = checksum
        return httpx.Response(200, headers=headers)

    def _copy(self, request: httpx.Request, name: str, bucket: Bucket, key: str) -> httpx.Response:
        source, _, source_query = request.headers["x-amz-copy-source"].partition("?")
        source_bucket, _, source_key = unquote(source).lstrip("/").partition("/")
        wanted = dict(parse_qsl(source_query)).get("versionId")
        origin = self.buckets.get(source_bucket, Bucket())
        versions = origin.keys.get(source_key, [])
        found = next((v for v in versions if v.id == wanted), None) if wanted else self._latest(origin, source_key)
        if found is None or found.marker:
            return _error(404, "NoSuchKey", source_key)
        version = Version(
            id=self._next_version(bucket),
            data=found.data,
            modified=self.clock(),
            metadata=dict(found.metadata),
            sha256=found.sha256,
        )
        self._store(bucket, key, version)
        self._report(name, bucket, key, version, "s3:ObjectCreated:Copy")
        response = _xml(
            f"<CopyObjectResult {XMLNS}><LastModified>{_iso(version.modified)}</LastModified>"
            f"<ETag>{escape(version.etag)}</ETag></CopyObjectResult>"
        )
        if bucket.versioning:
            response.headers["x-amz-version-id"] = version.id
        return response

    def _delete(self, name: str, bucket: Bucket, key: str, params: dict[str, str]) -> httpx.Response:
        versions = bucket.keys.get(key, [])
        wanted = params.get("versionId")
        if wanted:
            gone = next((v for v in versions if v.id == wanted), None)
            if gone is not None:
                versions.remove(gone)
                if not versions:
                    bucket.keys.pop(key, None)
                self._report(name, bucket, key, gone, "s3:ObjectRemoved:Delete")
            headers = {"x-amz-version-id": wanted}
            if gone is not None and gone.marker:
                headers["x-amz-delete-marker"] = "true"
            return httpx.Response(204, headers=headers)
        if not bucket.versioning:
            if versions:
                self._report(name, bucket, key, versions[-1], "s3:ObjectRemoved:Delete")
            bucket.keys.pop(key, None)
            return httpx.Response(204)
        marker = Version(id=self._next_version(bucket), modified=self.clock(), marker=True)
        bucket.keys.setdefault(key, []).append(marker)
        self._report(name, bucket, key, marker, "s3:ObjectRemoved:DeleteMarkerCreated")
        return httpx.Response(204, headers={"x-amz-delete-marker": "true", "x-amz-version-id": marker.id})

    @staticmethod
    def _store(bucket: Bucket, key: str, version: Version) -> None:
        if bucket.versioning:
            bucket.keys.setdefault(key, []).append(version)
        else:
            bucket.keys[key] = [version]

    def _report(
        self, name: str, bucket: Bucket, key: str, version: Version, event: str, request: httpx.Request | None = None
    ) -> None:
        # An event as RustFS 1.0.7 posts it: what a user sent under its bare name beside the
        # content type, and the hash only among the headers of the request that wrote the file.
        if not bucket.events or self.on_event is None:
            return
        self._sequence += 1
        item: dict[str, object] = {"key": quote_plus(key), "sequencer": f"{self._sequence:016X}"}
        if bucket.versioning:
            item["versionId"] = version.id
        if not version.marker and "Removed" not in event:
            item["size"] = len(version.data)
            item["eTag"] = version.etag.strip('"')
            item["userMetadata"] = {"content-type": "application/octet-stream", **version.metadata}
        asked = {"principalId": self.keys.access_key}
        if request is not None:
            asked.update(
                (header, value)
                for header, value in request.headers.items()
                if header.startswith(("x-amz-meta-", "x-amz-checksum-", "if-"))
            )
        record = {
            "eventVersion": "2.0",
            "eventSource": "fake:s3",
            "eventTime": _iso(self.clock()),
            "eventName": event,
            "userIdentity": {"principalId": self.keys.access_key},
            "requestParameters": asked,
            "s3": {"s3SchemaVersion": "1.0", "bucket": {"name": name}, "object": item},
        }
        self.on_event(json.dumps({"EventName": event, "Key": f"{name}/{key}", "Records": [record]}).encode())
