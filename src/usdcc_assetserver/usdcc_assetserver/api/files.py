"""Reading a library: what the server is, a folder's entries, a file's facts, and URLs for the
store signed for one file each (docs/in-progress/ASSET_SERVER.md §5.1).

No file's bytes pass through here. A file is answered with a URL of the store's own, good for
minutes and for that one file, which the client then asks without any login.

A file's path with a pin, `oli/test.usda@3` or `oli/test.usda@approved`, is that revision of the
file (revisions.py): what was published, read through the store's version of it. A path is first
what it says, and a revision only when the library has nothing of that name.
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
from ..labels import is_label
from ..library import Libraries, is_hidden, is_path
from ..revisions import Manifest, Resolved, RevisionRefused, is_number, split_pin
from ..store import URL_SECONDS
from . import models
from .app import NAME, Caller, Reader, Refusal, label_lists_of, libraries_of, revisions_of, settings_of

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
        admin=user.runs_the_server,
        can=["read", "write", "revisions", "labels", "remove", "users", "libraries"],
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


def _published(path: str, manifest: Manifest) -> File:
    """A revision of a file as a file of the library: at its pinned path, with that version's facts."""
    return File("", path, manifest.size, _seconds(manifest.time), manifest.etag, manifest.version, manifest.sha256)


def _seconds(iso: str) -> float:
    try:
        return datetime.fromisoformat(iso.replace("Z", "+00:00")).timestamp()
    except ValueError:
        return 0.0


def _signed(libraries: Libraries, library: str, resolved: Resolved, download: str = "") -> str:
    """A URL of the store's for the version a revision names, under the key it was published at."""
    manifest = resolved.manifest
    return libraries.store.sign_get(library, manifest.stored_at, version=manifest.version, download=download)


def _saved_as(path: str, asked: models.UrlsRequest) -> str:
    """The name a browser saves the file under: without the pin, which would hide what kind it is."""
    if not asked.download:
        return ""
    pinned = split_pin(path)
    return (pinned.file if pinned is not None else path).rsplit("/", 1)[-1]


async def _tree(
    request: Request, library: str, folder: str, after: str, limit: int, whole: bool, label: str
) -> models.Tree:
    libraries, settings = libraries_of(request), settings_of(request)
    folder = clean(folder, "folder")
    if label and not is_label(label):
        raise Refusal(400, "bad_label", f"'label': '{label}' can't be a label")
    index = libraries.index
    most = settings.folder_limit
    if await asyncio.to_thread(index.folder, library, folder) is None:
        if await asyncio.to_thread(index.get, library, folder) is not None:
            raise Refusal(400, "not_a_folder", f"'{folder}' is a file")
        raise Refusal(404, "not_found", f"The library '{library}' has no folder '{folder}'")
    try:
        entries, more = await asyncio.to_thread(
            index.page,
            library,
            folder,
            after="" if whole else after,
            limit=most if whole else min(limit, most),
            label=label,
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
    # The labels of the page's files, in one question, each file's in the order of the library's list.
    names = [entry.name for entry in entries if entry.file]
    labels = await asyncio.to_thread(index.labels_in, library, folder, names[0], names[-1]) if names else {}
    order = (await label_lists_of(request).get(library)).ordered if labels else sorted

    def labelled(name: str) -> dict[str, int] | None:
        on = labels.get(name)
        return {label: on[label] for label in order(list(on))} if on else None

    return models.Tree(
        folder=folder,
        entries=[
            models.Entry.of_file(entry.name, entry.file, labelled(entry.name))
            if entry.file
            else models.Entry(name=entry.name, folder=True)
            for entry in entries
        ],
        next=more or None,
    )


_After = Annotated[str, Query(description="`next` of the page before")]
_Limit = Annotated[int, Query(ge=1, description="The most entries wanted; never more than the server's folder_limit")]
_Whole = Annotated[bool, Query(description="Every entry in one answer, or `too_many` when the folder has too many")]
_Label = Annotated[
    str,
    Query(description="Only the files with this label on a revision. The folders are listed as without it"),
]


@router.get(
    "/libraries/{library}/tree",
    summary="What's in the library's own folder",
    response_model_exclude_none=True,
    responses=_REFUSALS,
)
async def tree_of_library(
    request: Request,
    library: Reader,
    after: _After = "",
    limit: _Limit = 1000,
    whole: _Whole = False,
    label: _Label = "",
) -> models.Tree:
    return await _tree(request, library, "", after, limit, whole, label)


@router.get(
    "/libraries/{library}/tree/{folder:path}",
    summary="What's in a folder, by name, in pages",
    description=(
        "Folders whose name begins with a dot, as `.asset_info`, aren't among a folder's entries. One is listed "
        "when it's asked for by its own path. A file with labels on its revisions has them as `labels`."
    ),
    response_model_exclude_none=True,
    responses=_REFUSALS,
)
async def tree(
    request: Request,
    library: Reader,
    folder: str,
    after: _After = "",
    limit: _Limit = 1000,
    whole: _Whole = False,
    label: _Label = "",
) -> models.Tree:
    return await _tree(request, library, folder, after, limit, whole, label)


async def _file(libraries: Libraries, library: str, path: str) -> File | None:
    """The file by the index, or by the store when the index hasn't heard of it yet."""
    found = await asyncio.to_thread(libraries.index.get, library, path)
    if found is not None:
        return found
    if await asyncio.to_thread(libraries.index.folder, library, path) is not None:
        return None
    # The index is a moment behind the store (docs/in-progress/ASSET_SERVER.md §5.2).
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
        "and `x-usdcc-sha256` when it's known. A pinned path, `oli/test.usda@3` or `oli/test.usda@approved`, "
        "answers that revision's, with `x-usdcc-revision`, and `Cache-Control: immutable` for a number."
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
        file = _published(path, resolved.manifest)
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
        "run out: ask here again. A pinned path, `oli/test.usda@3`, is sent to that revision's version."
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
        if resolved is not None:
            return RedirectResponse(
                _signed(libraries, library, resolved), status_code=307, headers={"Cache-Control": "no-store"}
            )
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
        "with a dot). A path in `paths` may be pinned, `oli/test.usda@3`: its URL reads that revision. More files "
        "than the server's folder_limit is `too_many`."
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
                name = path.rsplit("/", 1)[-1] if asked.download else ""
                files.append((row, libraries.store.sign_get(library, row.path, download=name)))
                continue
            # A file of a revision: by its manifest. One that names nothing is missing as any.
            try:
                resolved = await _pinned(request, library, path)
            except RevisionRefused:
                resolved = None
            if resolved is None:
                # A browser saving a file it has just uploaded. A client that asks about many goes
                # by the index alone: each of these is a question to the store.
                unheard = await _file(libraries, library, path) if asked.download else None
                if unheard is None:
                    missing.append(path)
                else:
                    signed = libraries.store.sign_get(library, path, download=path.rsplit("/", 1)[-1])
                    files.append((unheard, signed))
                continue
            signed = _signed(libraries, library, resolved, _saved_as(path, asked))
            files.append((_published(path, resolved.manifest), signed))
    else:
        folder = clean(asked.folder or "", "folder")
        if await asyncio.to_thread(index.folder, library, folder) is None:
            raise Refusal(404, "not_found", f"The library '{library}' has no folder '{folder}'")
        below = await asyncio.to_thread(index.below, library, folder, most=most)
        if asked.download:
            raise Refusal(400, "bad_request", "`download` goes with `paths`")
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
