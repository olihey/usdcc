"""Reading a library: what the server is, a folder's entries, a file's facts, and URLs for the
store signed for one file each (docs/ASSET_SERVER.md §5.1).

No file's bytes pass through here. A file is answered with a URL of the store's own, good for
minutes and for that one file, which the client then asks without any login.

A path with a pin, `Props/Crate@12/Crate.usd` or `Props/Crate@approved/…`, is a file of that
revision (revisions.py): what was published, read through the store's version of it. A path is
first what it says, and a revision only when the library has nothing of that name.
"""

from __future__ import annotations

import asyncio
from datetime import datetime
from email.utils import formatdate
from typing import Annotated

from fastapi import APIRouter, Query, Request, Response
from fastapi.responses import RedirectResponse

from .. import __version__
from ..index import File
from ..library import Libraries, is_hidden, is_path
from ..revisions import PublishedFile, Resolved, RevisionRefused, is_number, split_pin
from ..store import URL_SECONDS
from . import models
from .app import NAME, Caller, Reader, Refusal, libraries_of, revisions_of, settings_of

router = APIRouter()

_REFUSALS = {
    400: {"model": models.Problem},
    401: {"model": models.Problem},
    403: {"model": models.Problem},
    404: {"model": models.Problem},
}

# Files the store was asked about and had no hash for, so a HEAD doesn't ask again for each.
_NO_HASH_KEPT = 100_000
_no_hash: dict[tuple[str, str, str], None] = {}


def clean(path: str, what: str) -> str:
    """The path as the index has it, or a refusal that says why it can't be one."""
    path = path.strip("/")
    if path and not is_path(path):
        raise Refusal(400, "bad_path", f"'{path}' can't be a {what}'s path in a library")
    return path


@router.get("", summary="What the server is, and the libraries the caller may use", responses={401: _REFUSALS[401]})
async def info(request: Request, user: Caller) -> models.Info:
    libraries, settings = libraries_of(request), settings_of(request)
    base = (settings.public_url or str(request.base_url)).rstrip("/")
    return models.Info(
        name=NAME,
        version=__version__,
        user=user.name,
        can=["read", "write", "revisions"],
        folder_limit=settings.folder_limit,
        url_seconds=URL_SECONDS,
        libraries=[
            models.LibraryInfo(name=name, url=f"{base}/api/v1/libraries/{name}", rights=sorted(user.rights(name)))
            for name in libraries.names
            if user.rights(name)
        ],
    )


async def _pinned(request: Request, library: str, path: str) -> Resolved | None:
    """The revision a pinned path names; None when it has no pin. A refusal when the pin names none."""
    return await revisions_of(request).resolve(library, path)


def _published(path: str, file: PublishedFile) -> File:
    """A file of a revision as a file of the library: at its pinned path, with that version's facts."""
    return File("", path, file.size, _seconds(file.time), file.etag, file.version, file.sha256)


def _seconds(iso: str) -> float:
    try:
        return datetime.fromisoformat(iso.replace("Z", "+00:00")).timestamp()
    except ValueError:
        return 0.0


def _pinned_tree(folder: str, resolved: Resolved, after: str, limit: int, whole: bool, most: int) -> models.Tree:
    """A folder of a revision: what its manifest has in it, by name, in pages as any folder."""
    inside = len(resolved.inside) + 1 if resolved.inside else 0
    entries: dict[str, models.Entry] = {}
    for path, file in resolved.below():
        name, _, rest = path[inside:].partition("/")
        if rest:
            entries.setdefault(name, models.Entry(name=name, folder=True))
        else:
            entries[name] = models.Entry.of_file(name, _published(f"{folder}/{name}", file))
    names = sorted(entries)
    if whole and len(names) > most:
        raise Refusal(
            400,
            "too_many",
            f"'{folder}' has more than {most:,} entries, which is the most that are listed at once. "
            "It's listed in pages: `limit` and `after`",
        )
    start = 0 if whole or not after else next((i for i, name in enumerate(names) if name > after), len(names))
    page = names[start : start + (most if whole else min(limit, most))]
    more = not whole and start + len(page) < len(names) and bool(page)
    return models.Tree(folder=folder, entries=[entries[name] for name in page], next=page[-1] if more else None)


async def _tree(request: Request, library: str, folder: str, after: str, limit: int, whole: bool) -> models.Tree:
    libraries, settings = libraries_of(request), settings_of(request)
    folder = clean(folder, "folder")
    index = libraries.index
    most = settings.folder_limit
    if await asyncio.to_thread(index.folder, library, folder) is None:
        resolved = await _pinned(request, library, folder)
        if resolved is not None and resolved.is_folder():
            return _pinned_tree(folder, resolved, after, limit, whole, most)
        if resolved is not None and resolved.file() is not None:
            raise Refusal(400, "not_a_folder", f"'{folder}' is a file")
        if await asyncio.to_thread(index.get, library, folder) is not None:
            raise Refusal(400, "not_a_folder", f"'{folder}' is a file")
        raise Refusal(404, "not_found", f"The library '{library}' has no folder '{folder}'")
    try:
        entries, more = await asyncio.to_thread(
            index.page, library, folder, after="" if whole else after, limit=most if whole else min(limit, most)
        )
    except ValueError as failure:
        raise Refusal(400, "bad_request", f"'after': {failure}") from failure
    if whole and more:
        raise Refusal(
            400,
            "too_many",
            f"'{folder}' has more than {most:,} entries, which is the most that are listed at once. "
            "It's listed in pages: `limit` and `after`",
        )
    return models.Tree(
        folder=folder,
        entries=[
            models.Entry.of_file(entry.name, entry.file) if entry.file else models.Entry(name=entry.name, folder=True)
            for entry in entries
        ],
        next=more or None,
    )


_After = Annotated[str, Query(description="`next` of the page before")]
_Limit = Annotated[int, Query(ge=1, description="The most entries wanted; never more than the server's folder_limit")]
_Whole = Annotated[bool, Query(description="Every entry in one answer, or `too_many` when the folder has too many")]


@router.get(
    "/libraries/{library}/tree",
    summary="What's in the library's own folder",
    response_model_exclude_none=True,
    responses=_REFUSALS,
)
async def tree_of_library(
    request: Request, library: Reader, after: _After = "", limit: _Limit = 1000, whole: _Whole = False
) -> models.Tree:
    return await _tree(request, library, "", after, limit, whole)


@router.get(
    "/libraries/{library}/tree/{folder:path}",
    summary="What's in a folder, by name, in pages",
    description="Folders whose name begins with a dot, as `.asset_info`, aren't listed.",
    response_model_exclude_none=True,
    responses=_REFUSALS,
)
async def tree(
    request: Request, library: Reader, folder: str, after: _After = "", limit: _Limit = 1000, whole: _Whole = False
) -> models.Tree:
    return await _tree(request, library, folder, after, limit, whole)


async def _file(libraries: Libraries, library: str, path: str) -> File | None:
    """The file by the index, or by the store when the index hasn't heard of it yet."""
    found = await asyncio.to_thread(libraries.index.get, library, path)
    if found is not None:
        return found
    if await asyncio.to_thread(libraries.index.folder, library, path) is not None:
        return None
    # The index is a moment behind the store (docs/ASSET_SERVER.md §5.2).
    stored = await libraries.store.head(library, path)
    if stored is None:
        return None
    return File(library, path, stored.size, stored.modified, stored.etag, stored.version, stored.sha256)


async def _with_hash(libraries: Libraries, file: File) -> File:
    """The file with its SHA-256, asked of the store once when the index has none."""
    asked = (file.library, file.path, file.etag)
    if file.sha256 or asked in _no_hash:
        return file
    stored = await libraries.store.head(file.library, file.path)
    if stored is not None and stored.etag == file.etag and stored.sha256:
        await asyncio.to_thread(libraries.index.fill_sha256, file.library, file.path, file.etag, stored.sha256)
        return File(file.library, file.path, file.size, file.time, file.etag, file.version, stored.sha256)
    if len(_no_hash) >= _NO_HASH_KEPT:
        _no_hash.clear()
    _no_hash[asked] = None
    return file


@router.head(
    "/libraries/{library}/files/{path:path}",
    summary="A file's size, time, ETag and SHA-256, as headers",
    description=(
        "`x-usdcc-kind` is `file` or `folder`. For a file: `x-usdcc-size`, `ETag` (the store's), `Last-Modified`, "
        "and `x-usdcc-sha256` when it's known."
    ),
    responses=_REFUSALS,
)
async def facts(request: Request, library: Reader, path: str) -> Response:
    libraries = libraries_of(request)
    path = clean(path, "file")
    file = await _file(libraries, library, path) if path else None
    revision: dict[str, str] = {}
    if file is None:
        if await asyncio.to_thread(libraries.index.folder, library, path) is not None:
            return Response(headers={"x-usdcc-kind": "folder"})
        resolved = await _pinned(request, library, path) if path else None
        if resolved is None:
            raise Refusal(404, "not_found", f"The library '{library}' has no file '{path}'")
        # Which revision a label is on now, and that a number's never changes.
        revision = {"x-usdcc-revision": str(resolved.revision)}
        published = resolved.file()
        if published is None:
            if resolved.is_folder():
                return Response(headers={"x-usdcc-kind": "folder", **revision})
            raise Refusal(404, "not_found", f"Revision {resolved.revision} of '{resolved.item}' has no '{path}'")
        file = _published(path, published)
    else:
        file = await _with_hash(libraries, file)
    headers = {
        **revision,
        "x-usdcc-kind": "file",
        "x-usdcc-size": str(file.size),
        "ETag": file.etag,
        "Last-Modified": formatdate(file.time, usegmt=True),
    }
    if file.sha256:
        headers["x-usdcc-sha256"] = file.sha256
    pinned = split_pin(path)
    if revision and pinned is not None and is_number(pinned.pin):
        headers["Cache-Control"] = "max-age=31536000, immutable"
    return Response(headers=headers)


@router.get(
    "/libraries/{library}/files/{path:path}",
    summary="A file: a redirect to the store",
    description=(
        "Answers `307` with a URL of the store's that reads this one file, good for some minutes. Ask it with no "
        "login; a `Range` or `If-None-Match` goes with that request. When the store answers `403` the URL has "
        "run out: ask here again."
    ),
    status_code=307,
    response_class=RedirectResponse,
    responses=_REFUSALS,
)
async def file(request: Request, library: Reader, path: str) -> RedirectResponse:
    libraries = libraries_of(request)
    path = clean(path, "file")
    if not path or await _file(libraries, library, path) is None:
        if await asyncio.to_thread(libraries.index.folder, library, path) is not None:
            raise Refusal(400, "not_a_file", f"'{path}' is a folder")
        resolved = await _pinned(request, library, path) if path else None
        published = resolved.file() if resolved is not None else None
        if published is not None:
            return RedirectResponse(
                libraries.store.sign_get(library, published.key, version=published.version),
                status_code=307,
                headers={"Cache-Control": "no-store"},
            )
        if resolved is not None and resolved.is_folder():
            raise Refusal(400, "not_a_file", f"'{path}' is a folder")
        raise Refusal(404, "not_found", f"The library '{library}' has no file '{path}'")
    # Never kept by anything between: the URL is a login for a few minutes.
    return RedirectResponse(
        libraries.store.sign_get(library, path), status_code=307, headers={"Cache-Control": "no-store"}
    )


@router.post(
    "/libraries/{library}/urls",
    summary="Many files at once: what each is, and a URL of the store's for it",
    description=(
        "Give `paths`, or a `folder` for every file in it and below (not what's in a folder whose name begins "
        "with a dot). More files than the server's folder_limit is `too_many`."
    ),
    response_model_exclude_none=True,
    responses=_REFUSALS,
)
async def urls(request: Request, library: Reader, asked: models.UrlsRequest) -> models.Urls:
    libraries, most = libraries_of(request), settings_of(request).folder_limit
    index = libraries.index
    if (asked.paths is None) == (asked.folder is None):
        raise Refusal(400, "bad_request", "Give either `paths` or `folder`")
    missing: list[str] = []
    if asked.paths is not None:
        if len(asked.paths) > most:
            raise Refusal(400, "too_many", f"That's {len(asked.paths):,} paths; one call takes up to {most:,}")
        paths = [clean(path, "file") for path in asked.paths]
        found = await asyncio.to_thread(lambda: [index.get(library, path) for path in paths])
        files = []
        for path, row in zip(paths, found, strict=True):
            if row is not None:
                files.append((row, libraries.store.sign_get(library, row.path)))
                continue
            # A file of a revision: by its manifest. One that names nothing is missing as any.
            try:
                resolved = await _pinned(request, library, path)
            except RevisionRefused:
                resolved = None
            published = resolved.file() if resolved is not None else None
            if published is None:
                missing.append(path)
                continue
            files.append(
                (
                    _published(path, published),
                    libraries.store.sign_get(library, published.key, version=published.version),
                )
            )
    else:
        folder = clean(asked.folder or "", "folder")
        if await asyncio.to_thread(index.folder, library, folder) is None:
            resolved = await _pinned(request, library, folder)
            if resolved is None or not resolved.is_folder():
                raise Refusal(404, "not_found", f"The library '{library}' has no folder '{folder}'")
            # An item's files at that revision, fetched together (docs/ASSET_SERVER.md §6).
            inside = len(resolved.inside) + 1 if resolved.inside else 0
            pinned = resolved.below()
            if len(pinned) > most:
                raise Refusal(400, "too_many", f"'{folder}' has more than {most:,} files in and below it")
            files = [
                (
                    _published(f"{folder}/{path[inside:]}", published),
                    libraries.store.sign_get(library, published.key, version=published.version),
                )
                for path, published in pinned
            ]
        else:
            below = await asyncio.to_thread(index.below, library, folder, most=most)
            if below is None:
                raise Refusal(400, "too_many", f"'{folder}' has more than {most:,} files in and below it")
            inside = len(folder) + 1 if folder else 0
            files = [
                (row, libraries.store.sign_get(library, row.path)) for row in below if not is_hidden(row.path[inside:])
            ]
    return models.Urls(
        files=[
            models.FileUrl(
                path=row.path,
                size=row.size,
                time=models.iso(row.time),
                etag=row.etag,
                sha256=row.sha256 or None,
                url=url,
            )
            for row, url in files
        ],
        missing=missing,
        expires=URL_SECONDS,
    )
