"""What the API takes and answers, as types. /openapi.json and /docs are made from these."""

from __future__ import annotations

from datetime import UTC, datetime

from pydantic import BaseModel, Field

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

    @classmethod
    def of_file(cls, name: str, file: File) -> Entry:
        return cls(
            name=name, folder=False, size=file.size, time=iso(file.time), etag=file.etag, sha256=file.sha256 or None
        )


class Tree(BaseModel):
    folder: str = Field(description="The folder's path; empty for the library's own")
    entries: list[Entry]
    next: str | None = Field(default=None, description="What `after` is for the next page; left out on the last")


class UrlsRequest(BaseModel):
    """Either the files by their paths, or a folder for every file in it and below."""

    paths: list[str] | None = None
    folder: str | None = None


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
