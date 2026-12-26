"""Writing to a library: uploads, a delete, a move (docs/in-progress/ASSET_SERVER.md §5.2).

An upload's bytes never pass through here. The server answers a URL of the store's, signed for
one key, one content, one condition and one user, and the client sends the file to the store
with it. The store decides between two writers, and there's no call to finish an upload: it
takes a whole file or none.

A delete and a move are the server's own calls to the store. The index hears of every one of
these from the store's events, as it hears of a file an S3 tool put there.
"""

from __future__ import annotations

import asyncio
import re

from fastapi import APIRouter, Request, Response

from .. import moves as jobs
from ..index import Index
from ..labels import INFO_FOLDER, is_own
from ..removes import Remove
from ..revisions import revisions_folder
from ..store import ANY, MAX_UPLOAD_BYTES, NEW, URL_SECONDS, quoted
from . import models
from .app import Caller, Reader, Refusal, Writer, libraries_of, moves_of, removes_of, revisions_of, settings_of
from .files import clean
from .revisions import refuse_pinned

router = APIRouter()

_REFUSALS = {
    400: {"model": models.Problem},
    401: {"model": models.Problem},
    403: {"model": models.Problem},
    404: {"model": models.Problem},
}
_OR_TAKEN = {**_REFUSALS, 409: {"model": models.Problem}}

_SHA256 = re.compile(r"[0-9a-f]{64}")
# An ETag as a header has it. It's signed into a URL as it is, so nothing else gets there.
_ETAG = re.compile(r'"[\x21\x23-\x7e]*"')


def _writable(path: str, what: str) -> str:
    """The path as the store has it, or a refusal: no path at all, or one that's the server's own."""
    path = clean(path, what)
    if not path:
        raise Refusal(400, "bad_path", f"A {what} has a path: the library's own folder isn't one to write")
    if is_own(path):
        raise Refusal(
            400, "bad_path", f"'{path}' is the server's own: only it writes a file's revisions and the list of labels"
        )
    return path


def _named_info(path: str) -> bool:
    return path.rsplit("/", 1)[-1] == INFO_FOLDER


def _file_above(index: Index, library: str, path: str) -> str:
    """The file that's where one of the path's folders would be; empty when none is."""
    names = path.split("/")
    for depth in range(1, len(names)):
        above = "/".join(names[:depth])
        if index.get(library, above) is not None:
            return above
    return ""


def _base(file: models.UploadFile) -> str:
    if file.base in (ANY, NEW):
        return file.base
    etag = quoted(file.base)
    if not _ETAG.fullmatch(etag):
        raise Refusal(
            400, "bad_request", f"'{file.path}': `base` is an ETag as the file was opened at, `{NEW}` or `{ANY}`"
        )
    return etag


@router.post(
    "/libraries/{library}/uploads",
    summary="Asks to write files: a URL of the store's for each",
    description=(
        "For each file, `PUT` its bytes to `url` with every one of `headers` exactly as answered, and no login. "
        "The store answers `200` with the new `ETag`; `412` when the file isn't at `base` any more, so someone "
        "saved in between; `400` when the bytes aren't the SHA-256 that was promised; `403` when a header was "
        "changed or left out, or the URL has run out. A file that has that content already is answered with "
        "`exists` and no URL. There's nothing to call afterwards. A folder's `.asset_info` is written as any "
        "other folder, but for `.asset_info/revisions` and the library's `.asset_info/labels.json`, which are "
        "the server's own: `bad_path`."
    ),
    response_model_exclude_none=True,
    responses=_REFUSALS,
)
async def uploads(request: Request, library: Writer, user: Caller, asked: models.UploadsRequest) -> models.Uploads:
    libraries, most = libraries_of(request), settings_of(request).folder_limit
    index, store = libraries.index, libraries.store
    if not asked.files:
        raise Refusal(400, "bad_request", "`files` names no file")
    if len(asked.files) > most:
        raise Refusal(400, "too_many", f"That's {len(asked.files):,} files; one call takes up to {most:,}")

    # Everything is checked before anything is signed.
    wanted: list[tuple[str, str, str]] = []
    for file in asked.files:
        path = _writable(file.path, "file")
        sha256 = file.sha256.lower()
        if not _SHA256.fullmatch(sha256):
            raise Refusal(400, "bad_request", f"'{path}': `sha256` is the content's SHA-256 as 64 hex digits")
        if file.size > MAX_UPLOAD_BYTES:
            raise Refusal(
                400,
                "too_large",
                f"'{path}' is {file.size:,} bytes. One upload takes up to {MAX_UPLOAD_BYTES:,}, and this server "
                "signs no upload in parts yet",
            )
        refuse_pinned(path)
        if _named_info(path):
            raise Refusal(400, "bad_path", f"'{path}' can't be a file: '{INFO_FOLDER}' is a folder's name")
        wanted.append((path, sha256, _base(file)))
    paths = {path for path, _, _ in wanted}
    if len(paths) != len(wanted):
        raise Refusal(400, "bad_request", "A path is named twice")

    def in_the_way() -> tuple[str, str]:
        for path in sorted(paths):
            names = path.split("/")
            if any("/".join(names[:depth]) in paths for depth in range(1, len(names))):
                return path, "its folder is asked for as a file in the same call"
            if index.folder(library, path) is not None:
                return path, "it's a folder"
            above = _file_above(index, library, path)
            if above:
                return path, f"'{above}' is a file, not a folder"
        return "", ""

    path, why = await asyncio.to_thread(in_the_way)
    if path:
        raise Refusal(
            400, "not_a_file" if why == "it's a folder" else "not_a_folder", f"'{path}' can't be written: {why}"
        )

    known = await asyncio.to_thread(lambda: [index.get(library, path) for path, _, _ in wanted])
    answers: list[models.Upload] = []
    for (path, sha256, base), row in zip(wanted, known, strict=True):
        # The index is a hint, and a moment behind: only the store says what a file is now.
        if row is not None and row.sha256 == sha256 and base != NEW:
            stored = await store.head(library, path)
            if stored is not None and stored.sha256 == sha256:
                answers.append(models.Upload(path=path, exists=True, etag=stored.etag))
                continue
        signed = store.sign_put(library, path, sha256=sha256, base=base, by=user.name)
        answers.append(models.Upload(path=path, url=signed.url, headers=dict(signed.headers)))
    return models.Uploads(files=answers, expires=URL_SECONDS)


@router.delete(
    "/libraries/{library}/files/{path:path}",
    summary="Removes a file",
    description=(
        "The store leaves a marker over the file's versions, which all stay. Removing that marker in the store "
        "brings the file back. A folder isn't removed this way: it's there while a file is under it."
    ),
    responses=_REFUSALS,
)
async def remove(request: Request, library: Writer, path: str) -> models.Removed:
    libraries = libraries_of(request)
    path = _writable(path, "file")
    refuse_pinned(path)
    # By the store, not the index: a file written a moment ago can be removed too.
    if await libraries.store.head(library, path) is None:
        if await asyncio.to_thread(libraries.index.folder, library, path) is not None:
            raise Refusal(400, "not_a_file", f"'{path}' is a folder: its files are removed one by one")
        raise Refusal(404, "not_found", f"The library '{library}' has no file '{path}'")
    removed = await libraries.store.delete(library, path)
    return models.Removed(path=path, marker=removed.marker, version=removed.version)


def _removed(remove: Remove) -> models.Remove:
    return models.Remove(
        id=remove.id,
        state=remove.state,
        files=remove.count,
        removed=remove.removed,
        failed=[models.NotRemoved(path=path, why=why) for path, why in remove.failed],
    )


def _refuse_busy(request: Request, library: str, paths: list[str]) -> None:
    """A refusal when one of `paths` is being moved or removed."""
    moving = moves_of(request).busy(library, *paths)
    if moving is not None:
        raise Refusal(409, "busy", f"'{moving.source}' is being moved to '{moving.target}': after that")
    removing = removes_of(request).busy(library, *paths)
    if removing is not None:
        raise Refusal(409, "busy", f"'{(*removing.files, *removing.folders)[0]}' is being removed: after that")


@router.post(
    "/libraries/{library}/remove",
    summary="Removes files and folders",
    description=(
        "Answered at once with `202` and an `id`, and `<library>/removes/<id>` says how far it is. A folder is every "
        "file in and below it. The store leaves a marker over each file, whose versions all stay, and the files' "
        "revisions go on being read by their number and label: what the server keeps in a `.asset_info` stays, "
        "also when that folder is removed. Nothing is removed when one of `paths` isn't there."
    ),
    status_code=202,
    responses=_OR_TAKEN,
)
async def remove_many(request: Request, library: Writer, user: Caller, asked: models.RemoveRequest) -> models.Remove:
    store, most = libraries_of(request).store, settings_of(request).folder_limit
    if not asked.paths:
        raise Refusal(400, "bad_request", "`paths` names nothing")
    if len(asked.paths) > most:
        raise Refusal(400, "too_many", f"That's {len(asked.paths):,} paths; one call takes up to {most:,}")
    paths = list(dict.fromkeys(_writable(path, "file") for path in asked.paths))
    for path in paths:
        refuse_pinned(path)
    limit = asyncio.Semaphore(jobs.AT_ONCE)

    # By the store, not the index: what was written a moment ago can be removed too.
    async def kind(path: str) -> str:
        async with limit:
            if await store.head(library, path) is not None:
                return "file"
            return "folder" if (await store.list_keys(library, prefix=path + "/", limit=1)).objects else ""

    kinds = dict(zip(paths, await asyncio.gather(*(kind(path) for path in paths)), strict=True))
    for path, found in kinds.items():
        if not found:
            raise Refusal(404, "not_found", f"The library '{library}' has no '{path}'")
    _refuse_busy(request, library, paths)
    started = removes_of(request).start(
        library,
        [path for path in paths if kinds[path] == "file"],
        [path for path in paths if kinds[path] == "folder"],
        by=user.name,
    )
    return _removed(started)


@router.get(
    "/libraries/{library}/removes/{remove}",
    summary="How far a remove is",
    description="Kept for an hour after it ended, and not across a restart of the server.",
    responses=_REFUSALS,
)
async def how_far_removed(request: Request, library: Reader, remove: str) -> models.Remove:
    found = removes_of(request).get(remove)
    if found is None or found.library != library:
        raise Refusal(404, "not_found", f"The library '{library}' has no remove '{remove}', or not any more")
    return _removed(found)


def _said(move: jobs.Move) -> models.Move:
    return models.Move(
        id=move.id,
        state=move.state,
        source=move.source,
        to=move.target,
        folder=move.folder,
        files=move.files,
        copied=move.copied,
        removed=move.removed,
        failed=[models.NotMoved(path=path, why=why) for path, why in move.failed],
    )


@router.post(
    "/libraries/{library}/move",
    summary="Moves or renames a file or a folder",
    description=(
        "A copy and a delete in the store for every file, started here: no bytes pass through the server. "
        "A file is moved before the answer, `200`. A folder's move is answered at once with `202` and its `id`, "
        "and `<library>/moves/<id>` says how far it is. `to` must be a path nothing has: `409 exists` otherwise. "
        "Every file is copied before any is removed, so a move that fails leaves nothing in neither place. A "
        "file's revisions go with it, and are counted in `files`; `409 exists` when `to` has revisions already, "
        "of a file that was there."
    ),
    responses={**_OR_TAKEN, 202: {"model": models.Move}},
)
async def move(
    request: Request, response: Response, library: Writer, user: Caller, asked: models.MoveRequest
) -> models.Move:
    libraries, moving = libraries_of(request), moves_of(request)
    index, store = libraries.index, libraries.store
    source, target = _writable(asked.source, "file"), _writable(asked.to, "file")
    if source == target:
        raise Refusal(400, "bad_request", "`from` and `to` are the same path")
    for path in (source, target):
        refuse_pinned(path)
        # It has the revisions of the files beside it, which stay with them and are made by no move.
        if _named_info(path):
            raise Refusal(400, "bad_path", f"'{path}' isn't moved, and nothing is moved there: it goes with its folder")
    if target.startswith(source + "/") or source.startswith(target + "/"):
        raise Refusal(400, "bad_request", f"'{source}' and '{target}' are one inside the other")
    _refuse_busy(request, library, [source, target])

    # What's there by the store itself, which the index is a moment behind.
    folder = False
    if await store.head(library, source) is None:
        folder = bool((await store.list_keys(library, prefix=source + "/", limit=1)).objects)
        if not folder:
            raise Refusal(404, "not_found", f"The library '{library}' has no '{source}'")
    taken = await store.head(library, target) is not None
    taken = taken or bool((await store.list_keys(library, prefix=target + "/", limit=1)).objects)
    if taken:
        raise Refusal(409, "exists", f"'{target}' is there already")
    above = await asyncio.to_thread(_file_above, index, library, target)
    if above:
        raise Refusal(400, "not_a_folder", f"'{target}' can't be written: '{above}' is a file, not a folder")

    # A file's revisions go with it, but never among those a file once at `target` left there.
    beside = ("", "")
    if not folder:
        beside = (revisions_folder(source) + "/", revisions_folder(target) + "/")
        if not (await store.list_keys(library, prefix=beside[0], limit=1)).objects:
            beside = ("", "")
        elif (await store.list_keys(library, prefix=beside[1], limit=1)).objects:
            raise Refusal(
                409, "exists", f"'{target}' has revisions already, of a file of that name: they'd be mixed with these"
            )

    started = moving.start(library, source, target, by=user.name, folder=folder, beside=beside)
    revisions_of(request).forget(library, source)
    if folder:
        response.status_code = 202
        return _said(started)
    done = await moving.wait(started)
    revisions_of(request).forget(library, source)
    if done.state != jobs.DONE:
        why = done.failed[0][1] if done.failed else "the store refused it"
        raise Refusal(502, "store_refused", f"'{source}' isn't moved: {why}")
    return _said(done)


@router.get(
    "/libraries/{library}/moves/{move}",
    summary="How far a folder's move is",
    description="Kept for an hour after it ended, and not across a restart of the server.",
    responses=_REFUSALS,
)
async def how_far(request: Request, library: Reader, move: str) -> models.Move:
    found = moves_of(request).get(move)
    if found is None or found.library != library:
        raise Refusal(404, "not_found", f"The library '{library}' has no move '{move}', or not any more")
    return _said(found)
