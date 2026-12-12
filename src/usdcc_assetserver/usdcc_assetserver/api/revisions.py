"""Revisions over the API: publishing an item, its history, and its labels (docs/ASSET_SERVER.md §6).

Reading a revision is reading a path with its pin, `Props/Crate@12/Crate.usd`, through the calls
of files.py; this is what makes and names them.
"""

from __future__ import annotations

import asyncio

from fastapi import APIRouter, Request, Response

from ..revisions import is_label, split_pin
from . import models
from .app import Caller, Labeller, Reader, Refusal, Writer, libraries_of, revisions_of, settings_of
from .files import clean

router = APIRouter()

_REFUSALS = {
    400: {"model": models.Problem},
    401: {"model": models.Problem},
    403: {"model": models.Problem},
    404: {"model": models.Problem},
    409: {"model": models.Problem},
}


async def refuse_pinned(request: Request, library: str, path: str) -> None:
    """A refusal when `path` writes into a revision: `Props/Crate@12/…` where `Props/Crate` is there.

    A revision is what was published, and stays so. A folder of another name with an `@`
    (`me@studio/`) is written as any other.
    """
    pinned = split_pin(path)
    if pinned is None:
        return
    index = libraries_of(request).index
    if await asyncio.to_thread(index.folder, library, pinned.item) is not None:
        raise Refusal(
            400,
            "pinned",
            f"'{path}' is in revision '{pinned.pin}' of '{pinned.item}', which can't be changed: write to "
            f"'{pinned.item}' and publish it",
        )


@router.post(
    "/libraries/{library}/revisions/{item:path}",
    summary="Publishes an item: its files as they are now become its next revision",
    description=(
        "An item is a folder. Its files, but not what's in a folder of it whose name begins with a dot, are kept "
        "as the revision with the store's version of each, and `<item>@<n>/…` reads them from then on. Saving "
        "changes only the newest; nothing is a revision until it's published. Items don't nest, and an item's "
        "path has no `@`."
    ),
    status_code=201,
    responses=_REFUSALS,
)
async def publish(
    request: Request, library: Writer, user: Caller, item: str, asked: models.PublishRequest
) -> models.Revision:
    item = clean(item, "folder")
    made = await revisions_of(request).publish(
        library, item, by=user.name, note=asked.note, most=settings_of(request).folder_limit
    )
    return models.Revision(
        revision=made.revision, time=made.time, by=made.by, note=made.note, files=len(made.files), labels=[]
    )


@router.get(
    "/libraries/{library}/revisions/{path:path}",
    summary="The revisions of the item a path is in, the newest first, with their labels",
    description=(
        "`path` is the item, or a file or folder in it, pinned or not: `item` says which item that is. A path "
        "in no item is answered for its own folder, a file's for the folder it's in, with no revisions: what "
        "publishing would make an item of. `item` is empty for a file directly in the library."
    ),
    responses=_REFUSALS,
)
async def history(request: Request, library: Reader, path: str) -> models.History:
    path = clean(path, "folder")
    revisions = revisions_of(request)
    item = await revisions.item_of(library, path)
    if not item:
        return models.History(item="", revisions=[], labels={})
    found = await revisions.history(library, item)
    labels = await revisions.labels(library, item)
    return models.History(
        item=item,
        revisions=[
            models.Revision(
                revision=one.revision, time=one.time, by=one.by, note=one.note, files=one.files, labels=list(one.labels)
            )
            for one in found
        ],
        labels={name: label.revision for name, label in sorted(labels.labels.items())},
    )


def _label(label: str) -> str:
    if not is_label(label):
        raise Refusal(
            400,
            "bad_label",
            f"'{label}' can't be a label: lowercase letters, digits, '-' and '_', beginning with a letter",
        )
    return label


@router.put(
    "/libraries/{library}/labels/{label}/{item:path}",
    summary="Puts a label on a revision, moving it from where it was",
    description="`<item>@<label>/…` reads that revision from then on. Needs the right `labels`.",
    responses=_REFUSALS,
)
async def set_label(
    request: Request, library: Labeller, user: Caller, label: str, item: str, asked: models.LabelRequest
) -> models.LabelSet:
    item, label = clean(item, "folder"), _label(label)
    made = await revisions_of(request).set_label(library, item, label, asked.revision, by=user.name)
    return models.LabelSet(item=item, label=label, revision=made.revision, by=made.by, time=made.time)


@router.delete(
    "/libraries/{library}/labels/{label}/{item:path}",
    summary="Takes a label off the item",
    description="Paths pinned to it no longer read anything. Needs the right `labels`.",
    status_code=204,
    responses=_REFUSALS,
)
async def remove_label(request: Request, library: Labeller, label: str, item: str) -> Response:
    item, label = clean(item, "folder"), _label(label)
    if not await revisions_of(request).remove_label(library, item, label):
        raise Refusal(404, "not_found", f"'{item}' has no label '{label}'")
    return Response(status_code=204)
