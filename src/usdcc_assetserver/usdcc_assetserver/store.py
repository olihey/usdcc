"""The S3 store, and the one module that knows S3 (docs/in-progress/ASSET_SERVER.md §4.1).

What the server needs of a store and nothing else: URLs signed for reading and for writing one
file, a handful of calls of its own for small files and listings, a library's bucket made, and
the store's events read. No file's bytes pass through here but the small ones the server writes
itself (a manifest, an assets.json).

Only what S3 itself defines: nothing of RustFS's own, so another store can take its place.
"""

from __future__ import annotations

import base64
import hashlib
import json
import re
from collections.abc import Callable, Iterable, Mapping
from dataclasses import dataclass, field
from datetime import UTC, datetime
from email.utils import parsedate_to_datetime
from urllib.parse import quote, unquote, unquote_plus, urlsplit
from xml.etree import ElementTree

import httpx

from . import sigv4
from .sigv4 import Keys

# What a write is based on (docs/in-progress/ASSET_SERVER.md §5.2): whichever version is there or
# none, no file at all, or else the ETag the file must still have.
ANY = "any"
NEW = "none"

# How long a signed URL is good for, in seconds, unless a call says.
URL_SECONDS = 300
# The most S3 takes in one upload, and in one copy: 5 GiB. More is an upload in parts, which
# this server doesn't sign (docs/in-progress/ASSET_SERVER.md §5.2).
MAX_UPLOAD_BYTES = 5 * 1024**3
# The most of a file get_small() reads: what the server reads itself is small.
SMALL_BYTES = 16 * 1024 * 1024

# What a browser sends with an upload that sign_put() signed, which the store must let it.
UPLOAD_HEADERS = ("content-type", "if-match", "if-none-match", "x-amz-checksum-sha256", "x-amz-meta-by")

_SHA256 = re.compile(r"[0-9a-f]{64}")
_META = "x-amz-meta-"


class StoreError(Exception):
    """The store refused a request, or didn't answer. `status` is 0 when it didn't answer."""

    def __init__(self, status: int, code: str, message: str) -> None:
        super().__init__(f"{code}: {message}" if message else code)
        self.status = status
        self.code = code
        self.message = message


class Conflict(StoreError):
    """A write whose condition didn't hold: the file isn't the version it was based on."""


@dataclass(frozen=True)
class Stored:
    """One version of one key, as the store has it."""

    key: str
    size: int = 0
    # As the store's header has it, quotes included: what a condition is given, unchanged.
    etag: str = ""
    modified: float = 0.0  # seconds since the epoch
    version: str = ""  # empty in a bucket that keeps no versions
    sha256: str = ""  # 64 hex digits, or empty when the store wasn't given one
    metadata: Mapping[str, str] = field(default_factory=dict)
    # A delete that left the versions under it (docs/in-progress/ASSET_SERVER.md §6).
    delete_marker: bool = False
    latest: bool = True


@dataclass(frozen=True)
class Page:
    objects: list[Stored]
    # What list_keys() takes as `after` for the next page; empty when this was the last.
    next: str = ""


@dataclass(frozen=True)
class Upload:
    """A signed URL for one upload, and the headers that must go with it exactly as they are."""

    url: str
    headers: Mapping[str, str]


@dataclass(frozen=True)
class Removed:
    version: str  # of the marker a delete left, or of the version that's gone
    marker: bool  # a marker was left: the versions are still there


@dataclass(frozen=True)
class StoreEvent:
    """One write or delete in a bucket, as the store reports it
    (docs/in-progress/ASSET_SERVER.md §8.1)."""

    bucket: str
    key: str
    kind: str  # "put" or "delete"
    version: str = ""
    etag: str = ""  # with quotes, as a header has it
    size: int = 0
    # Orders the events of one key, and with the key and version tells an event that came twice.
    sequencer: str = ""
    by: str = ""  # the store's user who did it
    metadata: Mapping[str, str] = field(default_factory=dict)
    sha256: str = ""
    time: float = 0.0


def sha256_to_header(digest: str) -> str:
    """64 hex digits as S3's x-amz-checksum-sha256 has them: base64."""
    if not _SHA256.fullmatch(digest):
        raise ValueError("A SHA-256 is 64 lowercase hex digits")
    return base64.b64encode(bytes.fromhex(digest)).decode()


def sha256_from_header(text: str) -> str:
    """And back. Empty for anything that isn't one."""
    try:
        raw = base64.b64decode(text, validate=True)
    except ValueError:
        return ""
    return raw.hex() if len(raw) == 32 else ""


def quoted(etag: str) -> str:
    """An ETag as a header has it. An event and some listings leave the quotes out."""
    etag = etag.strip()
    if not etag or etag.startswith(('"', "W/")):
        return etag
    return f'"{etag}"'


def _metadata_value(text: str) -> str:
    # A header's value is ASCII, and a signature takes runs of spaces as one.
    return quote(text, safe="@")


def _metadata_of(headers: Mapping[str, str]) -> dict[str, str]:
    return {
        name[len(_META) :].lower(): unquote(value) for name, value in headers.items() if name.lower().startswith(_META)
    }


# Headers of a file's own that a store lists beside what a user sent with it.
_NOT_METADATA = frozenset(
    {"content-type", "content-encoding", "content-language", "content-disposition", "cache-control", "expires", "etag"}
)


def _event_metadata(sent: Mapping[str, str]) -> dict[str, str]:
    """What was sent with a file as x-amz-meta-*, from an event's "userMetadata" (names in lowercase).

    RustFS 1.0.7 names them bare, "by", beside the file's content type; a store that keeps the
    header's whole name is read too.
    """
    found = {}
    for name, value in sent.items():
        if name.startswith(_META):
            name = name[len(_META) :]
        elif name in _NOT_METADATA or name.startswith("x-amz-"):
            continue
        found[name] = unquote(value)
    return found


def _lowered(found: object) -> dict[str, str]:
    return {str(name).lower(): str(value) for name, value in found.items()} if isinstance(found, dict) else {}


def _local(tag: str) -> str:
    return tag.rsplit("}", 1)[-1]


def _child(node: ElementTree.Element, name: str) -> str:
    for child in node:
        if _local(child.tag) == name:
            return child.text or ""
    return ""


def _xml(body: bytes) -> ElementTree.Element | None:
    try:
        # The store's own answers, over a connection this server opened.
        return ElementTree.fromstring(body)  # noqa: S314
    except ElementTree.ParseError:
        return None


def _seconds(text: str) -> float:
    """An ISO 8601 time, as S3's listings have them; 0 when it isn't one."""
    try:
        return datetime.fromisoformat(text).timestamp()
    except ValueError:
        return 0.0


def _http_seconds(text: str) -> float:
    try:
        return parsedate_to_datetime(text).timestamp()
    except (TypeError, ValueError):
        return 0.0


def check_endpoint(url: str) -> str:
    """A store's address: a scheme, a host and maybe a port. The path is signed, so it has none."""
    parts = urlsplit(url)
    if parts.scheme not in ("http", "https") or not parts.hostname:
        raise ValueError(f"A store's address is http://host:port or https://host, not {url!r}")
    if parts.path not in ("", "/") or parts.query or parts.fragment or parts.username:
        raise ValueError(
            f"A store's address has no path, query or login ({url!r}): what a signed URL signs is the "
            "store's own path, so the store needs a host name or a port to itself"
        )
    return f"{parts.scheme}://{parts.netloc}"


class Store:
    """An S3 store, by the address the server reaches it at.

    `public_url` is the address artists' machines reach it at, when that's another one: it's
    what signed URLs name, and nothing is ever sent to it from here.
    """

    def __init__(
        self,
        endpoint: str,
        keys: Keys,
        *,
        public_url: str = "",
        client: httpx.AsyncClient | None = None,
        clock: Callable[[], datetime] | None = None,
    ) -> None:
        self._endpoint = check_endpoint(endpoint)
        self._public = check_endpoint(public_url) if public_url else self._endpoint
        self._keys = keys
        self._owns_client = client is None
        self._client = client or httpx.AsyncClient(timeout=httpx.Timeout(30.0, connect=5.0))
        self._clock = clock or (lambda: datetime.now(UTC))

    @property
    def public_url(self) -> str:
        return self._public

    async def close(self) -> None:
        if self._owns_client:
            await self._client.aclose()

    # Signed URLs. No request is made.

    def sign_get(
        self, bucket: str, key: str, *, version: str = "", download: str = "", expires: int = URL_SECONDS
    ) -> str:
        """A URL that reads `key`, or that version of it. A Range goes with the request, unsigned.

        With `download`, a browser saves what it reads under that name and doesn't show it.
        """
        query = _version_query(version)
        if download:
            query.append(("response-content-disposition", f"attachment; filename*=UTF-8''{quote(download, safe='')}"))
        return sigv4.presign(
            self._keys, "GET", self._public, f"/{bucket}/{key}", expires=expires, now=self._clock(), query=query
        )

    def sign_put(
        self, bucket: str, key: str, *, sha256: str, base: str = ANY, by: str = "", expires: int = URL_SECONDS
    ) -> Upload:
        """A URL that writes `key`, if the content has that hash and the key is still at `base`.

        All of it is signed: a request that leaves a header out or changes one is refused by
        the store, as is one with other content (docs/in-progress/ASSET_SERVER.md §5.2).
        """
        headers = self._write_headers(sha256, base, {"by": by} if by else {})
        url = sigv4.presign(
            self._keys, "PUT", self._public, f"/{bucket}/{key}", expires=expires, now=self._clock(), headers=headers
        )
        return Upload(url, headers)

    @staticmethod
    def _write_headers(sha256: str, base: str, metadata: Mapping[str, str]) -> dict[str, str]:
        headers = {"x-amz-checksum-sha256": sha256_to_header(sha256)}
        if base == NEW:
            headers["if-none-match"] = "*"
        elif base != ANY:
            headers["if-match"] = base
        for name, value in metadata.items():
            headers[_META + name.lower()] = _metadata_value(value)
        return headers

    # The server's own calls.

    async def list_keys(self, bucket: str, *, prefix: str = "", after: str = "", limit: int = 1000) -> Page:
        """The newest version of every key that starts with `prefix`, by key, a page at a time.

        A listing has no hashes and no metadata: head() has those.
        """
        query = [("list-type", "2"), ("max-keys", str(limit))]
        if prefix:
            query.append(("prefix", prefix))
        if after:
            query.append(("start-after", after))
        root = await self._xml_of("GET", f"/{bucket}", query=query)
        objects = [
            Stored(
                key=_child(node, "Key"),
                size=int(_child(node, "Size") or 0),
                etag=quoted(_child(node, "ETag")),
                modified=_seconds(_child(node, "LastModified")),
            )
            for node in root
            if _local(node.tag) == "Contents"
        ]
        more = _child(root, "IsTruncated") == "true" and bool(objects)
        return Page(objects, objects[-1].key if more else "")

    async def versions(self, bucket: str, key: str) -> list[Stored]:
        """Every version of `key` and the markers of its deletes, the newest first."""
        found: list[Stored] = []
        key_marker = version_marker = ""
        while True:
            query = [("versions", ""), ("prefix", key)]
            if key_marker:
                query += [("key-marker", key_marker), ("version-id-marker", version_marker)]
            root = await self._xml_of("GET", f"/{bucket}", query=query)
            for node in root:
                marker = _local(node.tag) == "DeleteMarker"
                if (not marker and _local(node.tag) != "Version") or _child(node, "Key") != key:
                    continue
                found.append(
                    Stored(
                        key=key,
                        size=int(_child(node, "Size") or 0),
                        etag=quoted(_child(node, "ETag")),
                        modified=_seconds(_child(node, "LastModified")),
                        version=_child(node, "VersionId"),
                        delete_marker=marker,
                        latest=_child(node, "IsLatest") == "true",
                    )
                )
            key_marker = _child(root, "NextKeyMarker")
            version_marker = _child(root, "NextVersionIdMarker")
            # Keys come in order: one past `key` means every version of it has been seen.
            if _child(root, "IsTruncated") != "true" or not key_marker or key_marker > key:
                return found

    async def head(self, bucket: str, key: str, *, version: str = "") -> Stored | None:
        """What the store has for `key`, with its hash and metadata. None when it isn't there."""
        response = await self._request(
            "HEAD", f"/{bucket}/{key}", query=_version_query(version), headers={"x-amz-checksum-mode": "ENABLED"}
        )
        if response.status_code == 404:
            return None
        if response.status_code != 200:
            raise _error(response)
        return _stored_from_headers(key, response)

    async def get_small(
        self, bucket: str, key: str, *, version: str = "", limit: int = SMALL_BYTES
    ) -> tuple[bytes, Stored] | None:
        """A small file's content: a manifest, an assets.json. None when it isn't there."""
        response = await self._request(
            "GET", f"/{bucket}/{key}", query=_version_query(version), headers={"x-amz-checksum-mode": "ENABLED"}
        )
        if response.status_code == 404:
            return None
        if response.status_code != 200:
            raise _error(response)
        if len(response.content) > limit:
            raise StoreError(200, "TooLarge", f"{key} is {len(response.content)} bytes, more than is read at once")
        return response.content, _stored_from_headers(key, response)

    async def put_small(
        self,
        bucket: str,
        key: str,
        data: bytes,
        *,
        base: str = ANY,
        metadata: Mapping[str, str] | None = None,
        content_type: str = "application/octet-stream",
    ) -> Stored:
        """Writes a small file of the server's own. Conflict when `key` isn't at `base` any more."""
        digest = hashlib.sha256(data).hexdigest()
        headers = self._write_headers(digest, base, metadata or {})
        headers["content-type"] = content_type
        response = await self._request("PUT", f"/{bucket}/{key}", headers=headers, content=data)
        if response.status_code == 412 or (response.status_code in (404, 409) and base not in (ANY, NEW)):
            # A key that's gone can't be the version it was based on either.
            raise Conflict(response.status_code, "Conflict", f"{key} isn't the version this write was based on")
        if response.status_code != 200:
            raise _error(response)
        return Stored(
            key=key,
            size=len(data),
            etag=quoted(response.headers.get("etag", "")),
            modified=self._clock().timestamp(),
            version=response.headers.get("x-amz-version-id", ""),
            sha256=digest,
            metadata=dict(metadata or {}),
        )

    async def copy(self, bucket: str, source: str, key: str, *, source_version: str = "") -> Stored:
        """Copies `source` to `key` inside the store: what a move is made of (§5.2)."""
        origin = sigv4.encode(f"/{bucket}/{source}", keep_slash=True)
        if source_version:
            origin += f"?versionId={sigv4.encode(source_version)}"
        response = await self._request("PUT", f"/{bucket}/{key}", headers={"x-amz-copy-source": origin})
        root = _xml(response.content)
        # S3 can answer 200 and then an error in the body.
        if response.status_code != 200 or root is None or _local(root.tag) == "Error":
            raise _error(response)
        return Stored(
            key=key,
            etag=quoted(_child(root, "ETag")),
            modified=_seconds(_child(root, "LastModified")),
            version=response.headers.get("x-amz-version-id", ""),
        )

    async def delete(self, bucket: str, key: str, *, version: str = "") -> Removed:
        """Without `version`, leaves a marker over the versions; with it, removes that one for good."""
        response = await self._request("DELETE", f"/{bucket}/{key}", query=_version_query(version))
        if response.status_code not in (200, 204):
            raise _error(response)
        return Removed(
            version=response.headers.get("x-amz-version-id", version),
            marker=not version and response.headers.get("x-amz-delete-marker", "") == "true",
        )

    async def make_library(self, bucket: str, *, events: str = "") -> None:
        """The library's bucket, with its versions kept and its changes reported.

        `events` is the store's name for where it posts them, which is the store's own
        configuration: for RustFS an ARN such as "arn:rustfs:sqs::primary:webhook". Without
        one the bucket reports nothing, and only a scan sees what changed. Doing it again
        changes nothing.
        """
        body = b""
        if self._keys.region != "us-east-1":
            body = (
                '<CreateBucketConfiguration xmlns="http://s3.amazonaws.com/doc/2006-03-01/">'
                f"<LocationConstraint>{self._keys.region}</LocationConstraint></CreateBucketConfiguration>"
            ).encode()
        made = await self._request("PUT", f"/{bucket}", content=body)
        if made.status_code != 200:
            error = _error(made)
            # Some stores say "exists" for a bucket of one's own too. One that's someone else's
            # refuses the next call.
            if error.code not in ("BucketAlreadyOwnedByYou", "BucketAlreadyExists"):
                raise error
        await self.prepare_library(bucket, events=events)

    async def prepare_library(self, bucket: str, *, events: str = "") -> None:
        """What make_library() does to a bucket that's there: its versions kept, its changes reported."""
        await self._expect_ok(
            "PUT",
            f"/{bucket}",
            query=[("versioning", "")],
            content=(
                b'<VersioningConfiguration xmlns="http://s3.amazonaws.com/doc/2006-03-01/">'
                b"<Status>Enabled</Status></VersioningConfiguration>"
            ),
        )
        if events:
            await self._expect_ok(
                "PUT",
                f"/{bucket}",
                query=[("notification", "")],
                content=(
                    '<NotificationConfiguration xmlns="http://s3.amazonaws.com/doc/2006-03-01/">'
                    f"<QueueConfiguration><Queue>{_escape(events)}</Queue>"
                    "<Event>s3:ObjectCreated:*</Event><Event>s3:ObjectRemoved:*</Event>"
                    "</QueueConfiguration></NotificationConfiguration>"
                ).encode(),
            )

    async def has_bucket(self, bucket: str) -> bool:
        """Whether the store has the bucket. StoreError for one that's someone else's."""
        response = await self._request("HEAD", f"/{bucket}")
        if response.status_code == 404:
            return False
        if response.status_code != 200:
            raise _error(response)
        return True

    async def takes_uploads_from(self, bucket: str, origin: str) -> bool:
        """Whether a browser may send a file to the bucket from a page of `origin`.

        Asked as a browser asks, with no login, so it's true however the store was told: by
        allow_uploads(), or by a setting of its own (docs/done/ASSET_SERVER_WEB.md §5.2).
        """
        try:
            response = await self._client.request(
                "OPTIONS",
                f"{self._endpoint}/{bucket}/page",
                headers={
                    "origin": origin,
                    "access-control-request-method": "PUT",
                    "access-control-request-headers": ",".join(UPLOAD_HEADERS),
                },
            )
        except httpx.HTTPError as failure:
            raise StoreError(0, "Unreachable", f"The store at {self._endpoint} didn't answer: {failure}") from failure
        allowed = response.headers.get("access-control-allow-origin", "")
        return response.status_code in (200, 204) and allowed in (origin, "*")

    async def allow_uploads(self, bucket: str, origin: str) -> None:
        """Lets pages of `origin` send files to the bucket and read what it answers.

        S3 has one document of such rules for a bucket: the ones that are there are kept.
        """
        found = await self._request("GET", f"/{bucket}", query=[("cors", "")])
        rules = []
        if found.status_code == 200:
            root = _xml(found.content)
            for node in root if root is not None else ():
                if _local(node.tag) == "CORSRule":
                    rules.append([(_local(part.tag), part.text or "") for part in node])
        elif found.status_code != 404:
            raise _error(found)
        ours = [
            ("AllowedOrigin", origin),
            ("AllowedMethod", "PUT"),
            *(("AllowedHeader", header) for header in UPLOAD_HEADERS),
            ("ExposeHeader", "ETag"),
        ]
        if any(sorted(rule) == sorted(ours) for rule in rules):
            return
        body = "".join(
            "<CORSRule>" + "".join(f"<{name}>{_escape(value)}</{name}>" for name, value in rule) + "</CORSRule>"
            for rule in [*rules, ours]
        )
        content = (
            f'<CORSConfiguration xmlns="http://s3.amazonaws.com/doc/2006-03-01/">{body}</CORSConfiguration>'
        ).encode()
        # S3 wants this call's content hashed in a header of its own. Not for security.
        digest = base64.b64encode(hashlib.md5(content, usedforsecurity=False).digest()).decode()
        response = await self._request(
            "PUT", f"/{bucket}", query=[("cors", "")], headers={"content-md5": digest}, content=content
        )
        if response.status_code not in (200, 204):
            raise _error(response)

    async def keeps_versions(self, bucket: str) -> bool:
        root = await self._xml_of("GET", f"/{bucket}", query=[("versioning", "")])
        return _child(root, "Status") == "Enabled"

    async def reports_to(self, bucket: str) -> str:
        """The store's name for where it posts the bucket's changes; empty when it posts none."""
        root = await self._xml_of("GET", f"/{bucket}", query=[("notification", "")])
        for node in root.iter():
            if _local(node.tag) in ("Queue", "Topic", "CloudFunction") and (node.text or "").strip():
                return (node.text or "").strip()
        return ""

    async def request(
        self,
        method: str,
        path: str,
        *,
        query: Iterable[tuple[str, str]] = (),
        headers: Mapping[str, str] | None = None,
        content: bytes = b"",
    ) -> httpx.Response:
        """Any request, signed as the server's own: for the store's tests, which remove what they made."""
        return await self._request(method, path, query=query, headers=headers, content=content)

    async def _request(
        self,
        method: str,
        path: str,
        *,
        query: Iterable[tuple[str, str]] = (),
        headers: Mapping[str, str] | None = None,
        content: bytes = b"",
    ) -> httpx.Response:
        pairs = list(query)
        signed = sigv4.sign(
            self._keys,
            method,
            self._endpoint,
            path,
            now=self._clock(),
            query=pairs,
            headers=headers,
            payload_hash=hashlib.sha256(content).hexdigest(),
        )
        url = self._endpoint + sigv4.encode(path, keep_slash=True)
        if pairs:
            url += "?" + sigv4.canonical_query(pairs)
        try:
            return await self._client.request(method, url, headers=signed, content=content)
        except httpx.HTTPError as failure:
            raise StoreError(0, "Unreachable", f"The store at {self._endpoint} didn't answer: {failure}") from failure

    async def _expect_ok(
        self, method: str, path: str, *, query: Iterable[tuple[str, str]] = (), content: bytes = b""
    ) -> httpx.Response:
        response = await self._request(method, path, query=query, content=content)
        if response.status_code not in (200, 204):
            raise _error(response)
        return response

    async def _xml_of(self, method: str, path: str, *, query: Iterable[tuple[str, str]]) -> ElementTree.Element:
        response = await self._expect_ok(method, path, query=query)
        root = _xml(response.content)
        if root is None:
            raise StoreError(response.status_code, "NotXml", f"the store's answer to {method} {path} isn't XML")
        return root


def _version_query(version: str) -> list[tuple[str, str]]:
    return [("versionId", version)] if version else []


def _escape(text: str) -> str:
    return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def _stored_from_headers(key: str, response: httpx.Response) -> Stored:
    headers = response.headers
    return Stored(
        key=key,
        size=int(headers.get("content-length", "0") or 0),
        etag=quoted(headers.get("etag", "")),
        modified=_http_seconds(headers.get("last-modified", "")),
        version=headers.get("x-amz-version-id", ""),
        sha256=sha256_from_header(headers.get("x-amz-checksum-sha256", "")),
        metadata=_metadata_of(headers),
    )


def _error(response: httpx.Response) -> StoreError:
    root = _xml(response.content) if response.content else None
    code = _child(root, "Code") if root is not None else ""
    message = _child(root, "Message") if root is not None else ""
    return StoreError(response.status_code, code or f"HTTP {response.status_code}", message)


def parse_events(body: bytes | str) -> list[StoreEvent]:
    """The writes and deletes in a post of the store's, in S3's event format (§8.1).

    Anything that isn't a write or a delete of an object is left out, and so is a record
    that names no bucket or key. ValueError when the body isn't such a post at all.
    """
    try:
        posted = json.loads(body)
    except ValueError as failure:
        raise ValueError("The store's post isn't JSON") from failure
    records = posted.get("Records") if isinstance(posted, dict) else None
    if not isinstance(records, list):
        raise ValueError('The store\'s post has no "Records"')
    events = []
    for record in records:
        if not isinstance(record, dict):
            continue
        name = str(record.get("eventName", ""))
        kind = "put" if "ObjectCreated" in name else "delete" if "ObjectRemoved" in name else ""
        s3 = record.get("s3") or {}
        item = s3.get("object") or {}
        bucket = str((s3.get("bucket") or {}).get("name", ""))
        # A key is escaped as in a form: a space is a plus.
        key = unquote_plus(str(item.get("key", "")))
        if not kind or not bucket or not key:
            continue
        sent = _lowered(item.get("userMetadata"))
        # The hash, where a store says it: with the file, or, as RustFS 1.0.7 does, only among
        # the headers of the request that wrote it. The store held the bytes to that header
        # before it took them (§4.1), so for a write it's the file's.
        checksum = sent.get("x-amz-checksum-sha256", "") or str(item.get("checksumSHA256", "") or "")
        if not checksum and kind == "put":
            checksum = _lowered(record.get("requestParameters")).get("x-amz-checksum-sha256", "")
        events.append(
            StoreEvent(
                bucket=bucket,
                key=key,
                kind=kind,
                version=str(item.get("versionId", "") or ""),
                etag=quoted(str(item.get("eTag", "") or "")),
                size=int(item.get("size", 0) or 0),
                sequencer=str(item.get("sequencer", "") or ""),
                by=str((record.get("userIdentity") or {}).get("principalId", "")),
                metadata=_event_metadata(sent),
                sha256=sha256_from_header(checksum),
                time=_seconds(str(record.get("eventTime", ""))),
            )
        )
    return events
