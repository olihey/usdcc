"""Revisions over the API: publishing files, a file's history, its labels, and the list of the
labels a library has (docs/done/FILE_REVISIONS.md §3.3, docs/done/REVISION_LABELS.md §3).

Reading a revision is reading a path with its pin, `oli/test.usda@3`, through the calls of
files.py; this is what makes and names them.
"""

from __future__ import annotations

from typing import Annotated

from fastapi import APIRouter, Header, Query, Request, Response

from ..auth import User
from ..labels import Kind, LabelList, why_not_a_label
from ..revisions import split_pin
from . import models
from .app import Admin, Caller, Reader, Refusal, Writer, label_lists_of, revisions_of, settings_of
from .files import clean

router = APIRouter()

_REFUSALS = {
    400: {"model": models.Problem},
    401: {"model": models.Problem},
    403: {"model": models.Problem},
    404: {"model": models.Problem},
    409: {"model": models.Problem},
}
_OR_CHANGED = {**_REFUSALS, 412: {"model": models.Problem}}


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
        labels=dict(sorted(labels.revisions().items())),
    )


def _label(label: str) -> str:
    refusal = why_not_a_label(label)
    if refusal:
        raise Refusal(400, "bad_label", refusal)
    return label


def _file(path: str) -> str:
    path = clean(path, "file")
    if not path:
        raise Refusal(400, "bad_path", "A label is on a file's revision: name the file")
    refuse_pinned(path)
    return path


def _may(user: User, library: str, label: str, needs: str) -> None:
    if not user.may(library, needs):
        raise Refusal(
            403,
            "not_allowed",
            f"'{user.name}' may not change '{label}' in the library '{library}': that needs `{needs}`",
        )


@router.put(
    "/libraries/{library}/labels/{label}/{file:path}",
    summary="Puts a label on a revision of a file",
    description=(
        "`<file>@<label>` reads the newest revision that has the label. A unique label comes off the revision it "
        "was on, and `moved_from` says which; another stays where it was too. The label is one of the library's "
        "list (`400 unknown_label`), not retired (`409 retired`), and the caller has the right it needs."
    ),
    response_model_exclude_none=True,
    responses=_REFUSALS,
)
async def put_label(
    request: Request, library: Reader, user: Caller, label: str, file: str, asked: models.LabelRequest
) -> models.LabelSet:
    file, label = _file(file), _label(label)
    kind = (await label_lists_of(request).get(library)).get(label)
    if kind is None:
        raise Refusal(400, "unknown_label", f"'{label}' isn't one of the labels of the library '{library}'")
    _may(user, library, label, kind.needs)
    if kind.retired:
        raise Refusal(409, "retired", f"'{label}' is retired: it stays where it is, and isn't put on any more")
    made, moved_from = await revisions_of(request).put_label(
        library, file, label, asked.revision, by=user.name, unique=kind.unique
    )
    return models.LabelSet(
        file=file, label=label, revision=made.revision, by=made.by, time=made.time, moved_from=moved_from or None
    )


@router.delete(
    "/libraries/{library}/labels/{label}/{file:path}",
    summary="Takes a label off a revision of a file, or off every one",
    description=(
        "With `revision`, off that one; without, off every revision of the file. `<file>@<label>` then reads the "
        "newest revision left with it, or nothing. `404` when it wasn't there. A retired label, and one from "
        "before the library had a list, can be taken off as any."
    ),
    status_code=204,
    responses=_REFUSALS,
)
async def remove_label(
    request: Request,
    library: Reader,
    user: Caller,
    label: str,
    file: str,
    revision: Annotated[int, Query(ge=1, description="The revision to take it off")] | None = None,
) -> Response:
    file, label = _file(file), _label(label)
    kind = (await label_lists_of(request).get(library)).get(label)
    # One that isn't on the list was typed before there was one: taken off as a label always was.
    _may(user, library, label, kind.needs if kind is not None else "labels")
    if not await revisions_of(request).remove_label(library, file, label, by=user.name, revision=revision or 0):
        where = f"revision {revision} of '{file}'" if revision else f"'{file}'"
        raise Refusal(404, "not_found", f"{where[0].upper()}{where[1:]} has no label '{label}'")
    return Response(status_code=204)


def _label_list(found: LabelList) -> models.LabelList:
    return models.LabelList(
        labels=[
            models.LabelKind(
                name=kind.name,
                description=kind.description,
                unique=kind.unique,
                needs=kind.needs,
                color=kind.color,
                retired=kind.retired,
            )
            for kind in found.kinds
        ],
        etag=found.etag,
        listed=bool(found.etag),
    )


@router.get(
    "/libraries/{library}/labels",
    summary="The labels a library has, in the order they're shown",
    description=(
        "Only these can be put on a revision. A library that was given no list has `approved`, unique. The `ETag` "
        "is the list's, for `If-Match` of a change."
    ),
    responses=_REFUSALS,
)
async def label_list(request: Request, response: Response, library: Reader) -> models.LabelList:
    found = await label_lists_of(request).read(library)
    if found.etag:
        response.headers["ETag"] = found.etag
    return _label_list(found)


@router.put(
    "/libraries/{library}/labels",
    summary="Sets the labels a library has",
    description=(
        "The whole list. Needs the right `admin`, and `If-Match` with the ETag the list was read at, left out "
        "when the library has none yet: `412 changed` when it's another by now. A label that's on a revision "
        "can't be taken out (`409 in_use`): retire it. A label on several revisions of a file can't be made "
        "unique (`409 not_unique`). A name can't be changed: another name is another label."
    ),
    responses=_OR_CHANGED,
)
async def set_label_list(
    request: Request,
    response: Response,
    library: Admin,
    asked: models.LabelListRequest,
    if_match: Annotated[str, Header(description="The ETag the list was read at")] = "",
) -> models.LabelList:
    kinds = [
        Kind(kind.name, kind.description.strip(), kind.unique, kind.needs, kind.color, kind.retired)
        for kind in asked.labels
    ]
    found = await label_lists_of(request).write(library, kinds, base=if_match.strip())
    response.headers["ETag"] = found.etag
    return _label_list(found)
