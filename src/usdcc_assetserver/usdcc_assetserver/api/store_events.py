"""What the store posts: every write and delete in a library's bucket (docs/in-progress/ASSET_SERVER.md §8.1).

Not a client's call. It comes with a token of the store's own, set where the store is set up
and given to the server with --events-token-file.
"""

from __future__ import annotations

import hmac

from fastapi import APIRouter, Request

from ..store import parse_events
from .app import Refusal, libraries_of, settings_of

router = APIRouter()

# An event is a kilobyte or two.
_MOST_BYTES = 1024 * 1024


@router.post(
    "/store-events",
    summary="The store's events",
    description="For the store, with the store's own token as `Authorization: Bearer`. S3's event format.",
)
async def store_events(request: Request) -> dict[str, int]:
    token = settings_of(request).events_token
    scheme, _, sent = request.headers.get("authorization", "").partition(" ")
    if not token or scheme.lower() != "bearer" or not hmac.compare_digest(sent.strip().encode(), token.encode()):
        raise Refusal(403, "not_allowed", "This is where the store reports, with a token of its own")
    if int(request.headers.get("content-length") or 0) > _MOST_BYTES:
        raise Refusal(413, "too_large", "That's more than an event of the store's")
    try:
        events = parse_events(await request.body())
    except ValueError as failure:
        raise Refusal(400, "bad_request", str(failure)) from failure
    # A store that can't be asked what a delete left is answered 503, and posts the event again.
    return {"applied": await libraries_of(request).apply(events)}
