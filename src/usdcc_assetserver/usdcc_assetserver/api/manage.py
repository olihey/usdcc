"""The server's libraries over the API (docs/done/ASSET_SERVER_WEB.md §5.5): listed, made, taken off, scanned.

Taking one off never touches its bucket. A bucket that's there is only taken when the call says
so: it may be something else's, and a library's bucket has its versions kept.
"""

from __future__ import annotations

import asyncio
import logging
from typing import Annotated

from fastapi import APIRouter, Query, Request, Response

from ..added import Added, why_not_an_origin
from ..library import Libraries, why_not_a_name
from ..store import StoreError
from . import models
from .app import Admin, Refusal, Root, added_of, libraries_of, settings_of

log = logging.getLogger("usdcc_assetserver")

router = APIRouter()

_REFUSALS = {status: {"model": models.Problem} for status in (400, 401, 403, 404, 409)}

# One library is made or taken off at a time.
_changing = asyncio.Lock()


def _origin(origin: str) -> str:
    refusal = why_not_an_origin(origin) if origin else ""
    if refusal:
        raise Refusal(400, "bad_origin", refusal)
    return origin


async def _managed(libraries: Libraries, added: Added, name: str, origin: str) -> models.ManagedLibrary:
    index, store = libraries.index, libraries.store
    served = name in libraries.names

    async def reports() -> bool | None:
        try:
            return bool(await store.reports_to(name))
        except StoreError:
            return None

    async def uploads() -> bool | None:
        try:
            return await store.takes_uploads_from(name, origin) if origin else None
        except StoreError:
            return None

    folder, scanned = await asyncio.to_thread(lambda: (index.folder(name, ""), index.scanned(name)))
    said = await asyncio.gather(reports(), uploads()) if served else (None, None)
    return models.ManagedLibrary(
        name=name,
        state="served" if served else "missing",
        fixed=name in added.fixed,
        files=folder.shown if folder else 0,
        scanned=models.iso(scanned) if scanned else None,
        scanning=libraries.scanning(name),
        reports=said[0],
        uploads=said[1],
    )


@router.get("/libraries", summary="The server's libraries, for who runs it", responses=_REFUSALS)
async def listed(
    request: Request,
    _: Root,
    origin: Annotated[str, Query(description="The address of a page, to say where it may upload")] = "",
) -> models.ManagedLibraries:
    libraries, added = libraries_of(request), added_of(request)
    _origin(origin)
    names = dict.fromkeys([*libraries.names, *added.names()])
    return models.ManagedLibraries(
        libraries=list(await asyncio.gather(*(_managed(libraries, added, name, origin) for name in names)))
    )


@router.post(
    "/libraries",
    summary="A library more: a bucket is made for it, or one that's there is taken",
    description=(
        "Served from then on, and after a restart too. A bucket that's there is `409 exists`, unless `existing` "
        "says it's meant: then its versions are kept from then on, its files are left as they are, and where it "
        "reports its changes is only set when it reports none. With `origin`, the page there may upload to it."
    ),
    status_code=201,
    responses=_REFUSALS,
)
async def create(request: Request, by: Root, asked: models.NewLibrary) -> models.ManagedLibrary:
    libraries, added, store = libraries_of(request), added_of(request), libraries_of(request).store
    name, events = asked.name, settings_of(request).events
    refusal = why_not_a_name(name)
    if refusal:
        raise Refusal(400, "bad_name", refusal)
    _origin(asked.origin)
    async with _changing:
        if name in libraries.names:
            raise Refusal(409, "exists", f"This server has the library '{name}' already")
        try:
            there = await store.has_bucket(name)
        except StoreError as failure:
            if failure.status in (301, 403):
                raise Refusal(
                    409, "not_ours", f"The store has a bucket '{name}' that this server's key may not use"
                ) from failure
            raise
        if there and not asked.existing:
            raise Refusal(409, "exists", f"The store has a bucket '{name}' already: add it as one that's there")
        if asked.existing and not there:
            raise Refusal(404, "not_found", f"The store has no bucket '{name}'")
        try:
            if there:
                reports = bool(await store.reports_to(name))
                await store.prepare_library(name, events="" if reports else events)
            else:
                await store.make_library(name, events=events)
            kept = await store.keeps_versions(name)
        except StoreError as failure:
            if failure.status == 403:
                log.warning("The store, about '%s': %s", name, failure)
                raise Refusal(
                    409,
                    "store_key",
                    f"The store doesn't let this server set up '{name}'. Make the bucket in the store, for the "
                    "server's key to use, and add it as one that's there",
                ) from failure
            raise
        if not kept:
            raise Refusal(409, "no_versions", f"The store doesn't keep the versions of '{name}': it can't be a library")
        if asked.origin:
            try:
                await store.allow_uploads(name, asked.origin)
            except StoreError as failure:
                # A library without uploads from the page is still one. The answer says so.
                log.warning("Uploads to '%s' from %s aren't allowed: %s", name, asked.origin, failure)
        await asyncio.to_thread(added.add, name)
        libraries.add(name)
        libraries.scan_soon(name)
    log.info("'%s' added the library '%s'", by.name, name)
    return await _managed(libraries, added, name, asked.origin)


@router.delete(
    "/libraries/{name}",
    summary="Takes a library off the server",
    description=(
        "Its bucket stays in the store with everything in it, and what users may do in it applies again when it's "
        "added again. `409 fixed` for one the server's command line has."
    ),
    status_code=204,
    responses=_REFUSALS,
)
async def take_off(request: Request, by: Root, name: str) -> Response:
    libraries, added = libraries_of(request), added_of(request)
    async with _changing:
        if name in added.fixed:
            raise Refusal(409, "fixed", f"'{name}' is on the server's command line: it's taken off there")
        if name not in libraries.names and name not in added.names():
            raise Refusal(404, "no_library", f"This server has no library '{name}'")
        await asyncio.to_thread(added.remove, name)
        libraries.drop(name)
    log.info("'%s' took the library '%s' off the server", by.name, name)
    return Response(status_code=204)


@router.post(
    "/libraries/{library}/scan",
    summary="Makes the server's index equal to the store",
    description="Started and not waited for: `GET /libraries` says when it ended.",
    status_code=202,
    response_class=Response,
    responses=_REFUSALS,
)
async def scan(request: Request, library: Admin) -> Response:
    libraries_of(request).scan_soon(library)
    return Response(status_code=202)


@router.post(
    "/libraries/{library}/allow-uploads",
    summary="Lets the page at an address upload to a library",
    description=(
        "Told to the store, as the bucket's CORS rules, beside those it has. `409 store_key` when the store doesn't "
        "let this server change them."
    ),
    status_code=204,
    responses=_REFUSALS,
)
async def allow_uploads(request: Request, _: Root, library: str, asked: models.OriginRequest) -> Response:
    libraries = libraries_of(request)
    if library not in libraries.names:
        raise Refusal(404, "no_library", f"This server has no library '{library}'")
    refusal = why_not_an_origin(asked.origin)
    if refusal:
        raise Refusal(400, "bad_origin", refusal)
    try:
        await libraries.store.allow_uploads(library, asked.origin)
    except StoreError as failure:
        if failure.status in (0, 500, 502, 503):
            raise
        log.warning("The store, about '%s': %s", library, failure)
        raise Refusal(
            409, "store_key", f"The store doesn't let this server change what may be sent to '{library}': set it there"
        ) from failure
    return Response(status_code=204)
