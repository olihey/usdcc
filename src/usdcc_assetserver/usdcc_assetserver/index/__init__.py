"""The index: what's in the libraries, kept beside the store so a folder is one question.

Everything in it is derived from the store, by the store's events and by a scan
(docs/in-progress/ASSET_SERVER.md §8.1). Deleted, it's built again equal. This is the interface;
sqlite.py is the one index there is.

Its calls block, on a disk: the server makes them on a thread.
"""

from __future__ import annotations

from collections.abc import Mapping, Sequence
from dataclasses import dataclass
from typing import Protocol


@dataclass(frozen=True)
class File:
    """The newest version of one file of a library."""

    library: str
    path: str
    size: int = 0
    time: float = 0.0  # seconds since the epoch
    etag: str = ""  # the store's, with its quotes
    version: str = ""  # the store's; empty when only a scan has seen the file
    sha256: str = ""  # 64 hex digits; empty until the store or an upload said it


@dataclass(frozen=True)
class Folder:
    """A folder exists while a file is somewhere under it, as in the store."""

    library: str
    path: str
    direct: int  # files directly in it
    under: int  # files in it and in every folder below
    shown: int = 0  # those of them in no folder whose name begins with a dot


@dataclass(frozen=True)
class Entry:
    """One line of a folder's listing."""

    name: str
    folder: bool
    file: File | None = None


@dataclass(frozen=True)
class Scanned:
    """What a scan found different from the index."""

    files: int = 0
    added: int = 0
    changed: int = 0
    removed: int = 0


def split(path: str) -> tuple[str, str]:
    """A path's folder and name. The library's own folder is the empty path."""
    folder, _, name = path.rpartition("/")
    return folder, name


class Index(Protocol):
    def get(self, library: str, path: str) -> File | None: ...

    def folder(self, library: str, path: str) -> Folder | None:
        """The folder, or None when no file is under it. The library's own folder always is."""

    def page(
        self, library: str, folder: str, *, after: str = "", limit: int = 1000, hidden: bool = False, label: str = ""
    ) -> tuple[list[Entry], str]:
        """The entries after the token `after`, by name, and the token for the next page.

        The token is empty when this was the last. A folder whose name begins with a dot is left
        out unless `hidden`, and so is one with nothing under it but such folders. With `label`,
        only the files a revision of which has it; the folders are all there. ValueError for a
        token that isn't one.
        """

    def below(self, library: str, folder: str, *, most: int) -> list[File] | None:
        """Every file in the folder and under it, by path; None when there are more than `most`."""

    def put(self, file: File, *, sequencer: str = "", now: float = 0.0) -> bool:
        """The file as an event of the store's says it is now.

        False, and nothing done, when an event of the same file with this sequencer or a later
        one was applied before: the store sends an event twice, and not always in order.
        """

    def remove(self, library: str, path: str, *, sequencer: str = "", now: float = 0.0) -> bool:
        """The file is gone. False as put() is."""

    def fill_sha256(self, library: str, path: str, etag: str, sha256: str) -> None:
        """The hash of the file, learned after the fact; kept if the file is still that ETag."""

    def set_labels(self, library: str, file: str, etag: str, labels: Mapping[str, Sequence[int]]) -> None:
        """The labels on the revisions of `file`, as its labels file of that ETag has them.

        An empty ETag is a labels file that's gone, and the file's labels with it.
        """

    def labels_in(self, library: str, folder: str, first: str, last: str) -> dict[str, dict[str, int]]:
        """For the files of `folder` named `first` to `last`: each label and the newest revision with it."""

    def stale_labels(self, library: str) -> list[tuple[str, str]]:
        """The files whose labels aren't those of their labels file as the index has it now: each
        with that file's ETag, empty when it's gone."""

    def label_used(self, library: str, label: str) -> bool:
        """Whether a revision of any file of the library has the label."""

    def label_shared(self, library: str, label: str) -> str:
        """A file with the label on more than one revision, the first by path; empty when there's none."""

    def begin_scan(self, library: str, now: float) -> int:
        """Starts a scan and answers its number, which the next two calls are given."""

    def scan_page(self, library: str, scan: int, files: Sequence[File]) -> tuple[int, int]:
        """A page of the store's listing. Answers how many were new, and how many changed.

        A file an event has told of since the scan began is left as the event said.
        """

    def end_scan(self, library: str, scan: int, now: float) -> int:
        """Removes what the scan didn't see, and answers how many that were."""

    def scanned(self, library: str) -> float:
        """When the last scan of the library ended; 0 when none has."""

    def count(self, library: str) -> int: ...

    def forget_events(self, before: float) -> None:
        """Drops what's remembered of events applied before then."""

    def close(self) -> None: ...
