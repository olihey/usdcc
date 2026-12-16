"""What the API takes and answers, as types. /openapi.json and /docs are made from these."""

from __future__ import annotations

from datetime import UTC, datetime
from typing import Literal

from pydantic import BaseModel, ConfigDict, Field

from ..index import File


def iso(seconds: float) -> str:
    """A time as the API says it: 2026-12-11T10:15:00.000Z."""
    return datetime.fromtimestamp(seconds, UTC).isoformat(timespec="milliseconds").replace("+00:00", "Z")


class Problem(BaseModel):
    """What every refusal answers, with the HTTP status that fits it."""

    code: str = Field(description="What went wrong, for a program: not_found, not_allowed, too_many, …")
    message: str = Field(description="The same as a sentence for the user")


class LibraryInfo(BaseModel):
    name: str
    url: str = Field(description="Where the library's calls are: <url>/tree, <url>/files/…, <url>/urls")
    rights: list[str] = Field(description="What the caller may do in it: read, write, meta, labels, admin")


class Info(BaseModel):
    name: str
    version: str
    user: str = Field(description="Whose token the call came with")
    admin: bool = Field(description="Whether they run the server: its users and its libraries")
    can: list[str] = Field(description="What this server does: read, and more as it's built")
    folder_limit: int = Field(description="The most entries a folder is listed with in one answer")
    url_seconds: int = Field(description="How long a signed URL is good for")
    libraries: list[LibraryInfo] = Field(description="The libraries the caller may do something in")


class Entry(BaseModel):
    name: str
    folder: bool
    size: int | None = None
    time: str | None = None
    etag: str | None = Field(default=None, description="The store's, with its quotes")
    sha256: str | None = Field(default=None, description="64 hex digits; left out while it isn't known")
    labels: dict[str, int] | None = Field(
        default=None,
        description=(
            "Each label on the file's revisions and the newest revision that has it, which `<file>@<label>` reads; "
            "in the order of the library's list. Left out for a file with none"
        ),
    )

    @classmethod
    def of_file(cls, name: str, file: File, labels: dict[str, int] | None = None) -> Entry:
        return cls(
            name=name,
            folder=False,
            size=file.size,
            time=iso(file.time),
            etag=file.etag,
            sha256=file.sha256 or None,
            labels=labels or None,
        )


class Tree(BaseModel):
    folder: str = Field(description="The folder's path; empty for the library's own")
    entries: list[Entry]
    next: str | None = Field(default=None, description="What `after` is for the next page; left out on the last")


class UrlsRequest(BaseModel):
    """Either the files by their paths, or a folder for every file in it and below."""

    paths: list[str] | None = None
    folder: str | None = None
    download: bool = Field(
        default=False, description="With `paths`: URLs a browser saves as a file of that name, and doesn't show"
    )


class FileUrl(BaseModel):
    path: str
    size: int
    time: str
    etag: str
    sha256: str | None = None
    url: str = Field(description="Reads the file from the store, with no login, until it runs out")


class Urls(BaseModel):
    files: list[FileUrl]
    missing: list[str] = Field(description="The paths asked for that aren't files of the library")
    expires: int = Field(description="Seconds the URLs are good for")


class UploadFile(BaseModel):
    path: str
    size: int = Field(ge=0, description="The file's size in bytes")
    sha256: str = Field(description="The content's SHA-256, 64 hex digits. The store takes no other content")
    base: str = Field(
        default="any",
        description=(
            "What the write is based on: the ETag the file was opened at, `none` for a file that must not be "
            "there yet, or `any` to write over whatever is"
        ),
    )


class UploadsRequest(BaseModel):
    files: list[UploadFile]


class Upload(BaseModel):
    """Either where to send the file, or that there's nothing to send."""

    path: str
    url: str | None = Field(default=None, description="Where to `PUT` the bytes, with no login, until it runs out")
    headers: dict[str, str] | None = Field(
        default=None, description="What must be sent with it, each exactly as it is here: they're signed"
    )
    exists: bool | None = Field(default=None, description="`true` when the file is that content already")
    etag: str | None = Field(default=None, description="With `exists`: the ETag the file has")


class Uploads(BaseModel):
    files: list[Upload] = Field(description="One for each file asked for, in that order")
    expires: int = Field(description="Seconds the URLs are good for")


class Removed(BaseModel):
    path: str
    marker: bool = Field(description="The store left a marker over the file's versions, which are all still there")
    version: str = Field(description="The marker's version in the store. Removing it there brings the file back")


class RemoveRequest(BaseModel):
    paths: list[str] = Field(description="Files, and folders for every file in and below them")


class NotRemoved(BaseModel):
    path: str
    why: str


class Remove(BaseModel):
    id: str = Field(description="What `<library>/removes/<id>` is asked with while it runs")
    state: str = Field(description="`running`, `done` or `failed`")
    files: int = Field(description="How many files there are to remove; 0 until they're counted")
    removed: int
    failed: list[NotRemoved] = Field(description="What's still there, with why; the first hundred")


class MoveRequest(BaseModel):
    model_config = ConfigDict(populate_by_name=True)

    source: str = Field(alias="from", description="A file or a folder")
    to: str = Field(description="The path it gets, which nothing has yet")


class NotMoved(BaseModel):
    path: str
    why: str


class Move(BaseModel):
    model_config = ConfigDict(populate_by_name=True)

    id: str = Field(description="What `<library>/moves/<id>` is asked with while it runs")
    state: str = Field(description="`running`, `done` or `failed`")
    source: str = Field(alias="from")
    to: str
    folder: bool
    files: int = Field(description="How many files there are to move; 0 until they're counted")
    copied: int
    removed: int = Field(description="How many are at their new path only")
    failed: list[NotMoved] = Field(description="What isn't moved, with why; the first hundred")


class PublishRequest(BaseModel):
    note: str = Field(default="", max_length=2000, description="What changed, for the history")
    files: list[str] | None = Field(
        default=None,
        description="For a folder: the names of the files in it to publish, instead of every one that changed",
    )


class Revision(BaseModel):
    """One revision of a file, as its history lists it."""

    revision: int
    time: str
    by: str
    note: str
    publish: str = Field(description="Shared by the revisions one publish made, of this file and others")
    labels: list[str] = Field(description="The labels on it")


class PublishedRevision(Revision):
    file: str = Field(description="The file it's a revision of")


class Published(BaseModel):
    published: list[PublishedRevision] = Field(description="The revisions made, one for each file, by path")
    unchanged: list[str] = Field(description="The files that are as their last revision has them, so got none")


class History(BaseModel):
    file: str
    revisions: list[Revision] = Field(description="The newest first")
    labels: dict[str, list[int]] = Field(
        description="Each label and the revisions it's on, the newest first: the one `<file>@<label>` reads"
    )


class LabelRequest(BaseModel):
    revision: int = Field(ge=1, description="The revision the label goes on")


class LabelSet(BaseModel):
    file: str
    label: str
    revision: int
    by: str = Field(description="Who put it on that revision")
    time: str
    moved_from: int | None = Field(
        default=None, description="For a unique label: the revision it came off, when it was on another"
    )


class LabelKind(BaseModel):
    """One label of a library's list."""

    name: str = Field(description="Lowercase letters, digits, '-' and '_', beginning with a letter")
    description: str = Field(default="", max_length=200, description="What it means, for a tooltip")
    unique: bool = Field(
        default=False,
        description="On one revision of a file at a time: put on another, it moves. Otherwise on as many as it's "
        "put on, and `<file>@<label>` reads the newest",
    )
    needs: Literal["write", "labels", "admin"] = Field(
        default="labels", description="The right to put it on a revision and to take it off"
    )
    color: str = Field(default="", description="green, amber, red, blue or grey; empty for none")
    retired: bool = Field(
        default=False, description="Still read where it is, and can be taken off, but isn't put on any more"
    )


class LabelListRequest(BaseModel):
    labels: list[LabelKind] = Field(description="The whole list, in the order it's shown")


class LabelList(BaseModel):
    labels: list[LabelKind] = Field(description="The library's labels, in the order they're shown")
    etag: str = Field(description="What `If-Match` is for a change of the list; empty while the library has none")
    listed: bool = Field(description="`false` while the library has no list of its own, and so `approved` alone")


class TokenInfo(BaseModel):
    """A token as it's listed: it was shown once, when it was made."""

    id: str
    made: str
    note: str


class UserInfo(BaseModel):
    name: str
    libraries: dict[str, list[str]] = Field(
        description="What they may do in each library, by its name; `*` is every library"
    )
    tokens: list[TokenInfo]


class UserList(BaseModel):
    users: list[UserInfo] = Field(description="By name")


class NewUser(BaseModel):
    name: str
    libraries: dict[str, list[str]] = Field(default_factory=dict)
    note: str = Field(default="", max_length=200, description="What their first token is for")


class RightsRequest(BaseModel):
    libraries: dict[str, list[str]] = Field(description="All of it: a library that isn't named, they may do nothing in")


class TokenRequest(BaseModel):
    note: str = Field(default="", max_length=200, description="What it's for")


class NewToken(BaseModel):
    user: str
    token: str = Field(description="Shown this once: the server keeps only its hash")


class ManagedLibrary(BaseModel):
    name: str
    state: str = Field(description="`served`, or `missing` when it was added and its bucket isn't to be had")
    fixed: bool = Field(description="Given on the server's command line, so it can't be taken off over the API")
    files: int = Field(description="How many files it has, without those the server keeps for itself")
    scanned: str | None = Field(description="When the last scan of it ended; none before the first has")
    scanning: bool
    reports: bool | None = Field(description="Whether the store posts its changes; `null` when the store didn't say")
    uploads: bool | None = Field(
        description="Whether a browser may upload from `origin`; `null` without one, or when the store didn't say"
    )


class ManagedLibraries(BaseModel):
    libraries: list[ManagedLibrary]


class NewLibrary(BaseModel):
    name: str
    existing: bool = Field(
        default=False,
        description="Take the bucket that's there. Without it, one that's there is refused: `409 exists`",
    )
    origin: str = Field(default="", description="The address of a page that may upload to it: https://assets.studio")


class OriginRequest(BaseModel):
    origin: str = Field(description="The address of the page, as a browser says it: https://assets.studio.local")
