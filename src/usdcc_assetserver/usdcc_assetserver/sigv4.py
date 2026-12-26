"""AWS Signature Version 4, as S3 wants it (docs/in-progress/ASSET_SERVER_IMPLEMENTATION.md §3.4).

Two things are signed here, and nothing is sent:

- a URL (`presign`), which whoever has it can use for one request until it runs out. Headers
  named in it must be sent exactly as they were signed: that's what holds a client to the
  condition and the hash of an upload (docs/in-progress/ASSET_SERVER.md §5.2).
- a request of the server's own (`sign`), by its headers.

Only what S3 defines: no session tokens, no chunked payloads, one region and one service.
"""

from __future__ import annotations

import hashlib
import hmac
from collections.abc import Iterable, Mapping
from dataclasses import dataclass
from datetime import UTC, datetime
from urllib.parse import quote, urlsplit

ALGORITHM = "AWS4-HMAC-SHA256"
# The payload's hash, for a request whose body isn't hashed before it goes.
UNSIGNED_PAYLOAD = "UNSIGNED-PAYLOAD"
EMPTY_SHA256 = hashlib.sha256(b"").hexdigest()
# S3 takes a signed URL for a week at most.
MAX_EXPIRES = 7 * 24 * 60 * 60


@dataclass(frozen=True)
class Keys:
    """An account of the store. The secret is never logged and never part of a URL."""

    access_key: str
    secret_key: str
    region: str = "us-east-1"

    def __repr__(self) -> str:
        return f"Keys(access_key={self.access_key!r}, region={self.region!r})"


def encode(text: str, *, keep_slash: bool = False) -> str:
    """Every byte but A-Z a-z 0-9 - . _ ~ as an escape, and '/' too unless `keep_slash`."""
    return quote(text, safe="/" if keep_slash else "")


def amz_date(now: datetime) -> str:
    """20130524T000000Z."""
    return now.astimezone(UTC).strftime("%Y%m%dT%H%M%SZ")


def host_of(endpoint: str) -> str:
    """The Host header a client sends for `endpoint`: without the scheme's own port."""
    parts = urlsplit(endpoint)
    host = parts.hostname or ""
    if ":" in host:
        host = f"[{host}]"
    default = {"http": 80, "https": 443}.get(parts.scheme)
    if parts.port is not None and parts.port != default:
        host = f"{host}:{parts.port}"
    return host


def canonical_query(query: Iterable[tuple[str, str]]) -> str:
    """The query as it's signed and as it's sent: escaped, and sorted by name then value."""
    pairs = sorted((encode(name), encode(value)) for name, value in query)
    return "&".join(f"{name}={value}" for name, value in pairs)


def scope_of(keys: Keys, date: str) -> str:
    return f"{date[:8]}/{keys.region}/s3/aws4_request"


def signature(
    keys: Keys,
    method: str,
    path: str,
    query: Iterable[tuple[str, str]],
    headers: Mapping[str, str],
    payload_hash: str,
    date: str,
) -> str:
    """The signature of one request, as 64 hex digits.

    `path` is as the store sees it, not escaped: "/show/Props/My Crate.usd". `headers` are the
    signed ones, the host among them. `date` is amz_date()'s.
    """
    signed = sorted((name.lower(), " ".join(value.split())) for name, value in headers.items())
    canonical = "\n".join(
        [
            method,
            encode(path, keep_slash=True),
            canonical_query(query),
            "".join(f"{name}:{value}\n" for name, value in signed),
            ";".join(name for name, _ in signed),
            payload_hash,
        ]
    )
    to_sign = "\n".join([ALGORITHM, date, scope_of(keys, date), hashlib.sha256(canonical.encode()).hexdigest()])
    key = f"AWS4{keys.secret_key}".encode()
    for part in (date[:8], keys.region, "s3", "aws4_request"):
        key = hmac.new(key, part.encode(), hashlib.sha256).digest()
    return hmac.new(key, to_sign.encode(), hashlib.sha256).hexdigest()


def presign(
    keys: Keys,
    method: str,
    endpoint: str,
    path: str,
    *,
    expires: int,
    now: datetime,
    query: Iterable[tuple[str, str]] = (),
    headers: Mapping[str, str] | None = None,
) -> str:
    """A URL for one `method` on `path` at `endpoint`, good for `expires` seconds from `now`.

    `headers` become part of the signature: the request must carry each with that value, or the
    store refuses it. `query` is what the request has besides the signature: a versionId.
    """
    if not 0 < expires <= MAX_EXPIRES:
        raise ValueError(f"A signed URL is good for 1 to {MAX_EXPIRES} seconds, not {expires}")
    signed = {name.lower(): value for name, value in (headers or {}).items()}
    signed["host"] = host_of(endpoint)
    date = amz_date(now)
    pairs = [
        *query,
        ("X-Amz-Algorithm", ALGORITHM),
        ("X-Amz-Credential", f"{keys.access_key}/{scope_of(keys, date)}"),
        ("X-Amz-Date", date),
        ("X-Amz-Expires", str(expires)),
        ("X-Amz-SignedHeaders", ";".join(sorted(signed))),
    ]
    signed_as = signature(keys, method, path, pairs, signed, UNSIGNED_PAYLOAD, date)
    return f"{endpoint.rstrip('/')}{encode(path, keep_slash=True)}?{canonical_query(pairs)}&X-Amz-Signature={signed_as}"


def sign(
    keys: Keys,
    method: str,
    endpoint: str,
    path: str,
    *,
    now: datetime,
    query: Iterable[tuple[str, str]] = (),
    headers: Mapping[str, str] | None = None,
    payload_hash: str = EMPTY_SHA256,
) -> dict[str, str]:
    """The headers to send with a request of the server's own: `headers`, and those that sign it.

    Every header given is signed. The host isn't among the result: the HTTP client sends it,
    from the same endpoint.
    """
    date = amz_date(now)
    sent = {name.lower(): value for name, value in (headers or {}).items()}
    sent["x-amz-date"] = date
    sent["x-amz-content-sha256"] = payload_hash
    signed = {**sent, "host": host_of(endpoint)}
    signed_as = signature(keys, method, path, query, signed, payload_hash, date)
    sent["authorization"] = (
        f"{ALGORITHM} Credential={keys.access_key}/{scope_of(keys, date)}, "
        f"SignedHeaders={';'.join(sorted(signed))}, Signature={signed_as}"
    )
    return sent
