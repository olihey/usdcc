"""Revisions over the API: publishing files, a file's history, and its labels
(docs/FILE_REVISIONS.md §3.3).

Reading a revision is reading a path with its pin, `oli/test.usda@3`, through the calls of
files.py; this is what makes and names them.
"""

from __future__ import annotations

from fastapi import APIRouter, Request, Response

from ..revisions import is_label, split_pin
from . import models
from .app import Caller, Labeller, Reader, Refusal, Writer, revisions_of, settings_of
from .files import clean

router = APIRouter()

_REFUSALS = {
    400: {"model": models.Problem},
    401: {"model": models.Problem},
    403: {"model": models.Problem},
    404: {"model": models.Problem},
    409: {"model": models.Problem},
}


def refuse_pinned(path: str) -> None:
    """A refusal when `path` is a revision: `oli/test.usda@3`, which is what was published, and stays so.

    A folder with an `@` in its name (`oli@3/`) and a file whose `@` is followed by no pin
    (`me@studio.txt`) are written as any other.
    """
    pinned = split_pin(path)
    if pinned is not None:
        raise Refusal(
            400,
            "pinned",
            f"'{path}' is revision '{pinned.pin}' of '{pinned.file}', which can't be changed: write to "
            f"'{pinned.file}' and publish it",
        )


@router.post(
    "/libraries/{library}/revisions/{path:path}",
    summary="Publishes a file, or the files of a folder: each as it is now becomes its next revision",
    description=(
        "For a file, that file. For a folder, every file directly in it (not in a folder of it, and not one whose "
        "name begins with a dot) that changed since its last revision, or only those `files` names. Each file "
        "gets a revision of its own, numbered from 1, which `<file>@<n>` reads from then on; the revisions one "
        "publish made share their `publish`. A file whose content is its last revision's gets none, and is in "
        "`unchanged`. `201` when a revision was made, `200` when none was. Saving changes only the newest; "
        "nothing is a revision until it's published."
    ),
    status_code=201,
    responses={**_REFUSALS, 200: {"model": models.Published}},
)
async def publish(
    request: Request, response: Response, library: Writer, user: Caller, path: str, asked: models.PublishRequest
) -> models.Published:
    path = clean(path, "file")
    refuse_pinned(path)
    done = await revisions_of(request).publish(
        library, path, by=user.name, note=asked.note, names=asked.files, most=settings_of(request).folder_limit
    )
    if not done.made:
        response.status_code = 200
    return models.Published(
        published=[
            models.PublishedRevision(
                file=made.file,
                revision=made.revision,
                time=made.time,
                by=made.by,
                note=made.note,
                publish=made.publish,
                labels=[],
            )
            for made in done.made
        ],
        unchanged=done.unchanged,
    )


@router.get(
    "/libraries/{library}/revisions/{path:path}",
    summary="The revisions of a file, the newest first, with their labels",
    description=(
        "`path` is a file, pinned or not: the answer is the same file's. A file that was never published has no "
        "revisions; one that was deleted keeps them. A folder has none: `400 not_a_file`."
    ),
    responses=_REFUSALS,
)
async def history(request: Request, library: Reader, path: str) -> models.History:
    path = clean(path, "file")
    revisions = revisions_of(request)
    file = await revisions.file_of(library, path)
    found = await revisions.history(library, file)
    labels = await revisions.labels(library, file)
    return models.History(
        file=file,
        revisions=[
            models.Revision(
                revision=one.revision,
                time=one.time,
                by=one.by,
                note=one.note,
                publish=one.publish,
                labels=list(one.labels),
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


def _file(path: str) -> str:
    path = clean(path, "file")
    if not path:
        raise Refusal(400, "bad_path", "A label is on a file's revision: name the file")
    refuse_pinned(path)
    return path


@router.put(
    "/libraries/{library}/labels/{label}/{file:path}",
    summary="Puts a label on a revision of a file, moving it from where it was",
    description="`<file>@<label>` reads that revision from then on. Needs the right `labels`.",
    responses=_REFUSALS,
)
async def set_label(
    request: Request, library: Labeller, user: Caller, label: str, file: str, asked: models.LabelRequest
) -> models.LabelSet:
    file, label = _file(file), _label(label)
    made = await revisions_of(request).set_label(library, file, label, asked.revision, by=user.name)
    return models.LabelSet(file=file, label=label, revision=made.revision, by=made.by, time=made.time)


@router.delete(
    "/libraries/{library}/labels/{label}/{file:path}",
    summary="Takes a label off a file",
    description="`<file>@<label>` no longer reads anything. `404` when the file has no such label. Needs the right "
    "`labels`.",
    status_code=204,
    responses=_REFUSALS,
)
async def remove_label(request: Request, library: Labeller, label: str, file: str) -> Response:
    file, label = _file(file), _label(label)
    if not await revisions_of(request).remove_label(library, file, label):
        raise Refusal(404, "not_found", f"'{file}' has no label '{label}'")
    return Response(status_code=204)
