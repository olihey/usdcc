"""Revisions: a file as someone published it, kept in the store (docs/done/FILE_REVISIONS.md §3).

Publishing is a deliberate step (decided 2026-12-12, docs/in-progress/ASSET_SERVER.md §16 #1): a save
changes the newest, the plain key, and nothing else. A revision is made when someone publishes a
file, or a folder of files, and is a manifest of that one file as it was then, with the store's
version. Each file has its own numbers from 1, its own labels and its own history, beside it:

    oli/test.usda
    oli/.asset_info/revisions/test.usda/3.json
    {"format": "usdcc-revision", "version": 2, "revision": 3, "file": "oli/test.usda",
     "time": "2026-12-12T14:03:11.000Z", "by": "anna", "note": "darker varnish",
     "publish": "Kd2…", "size": 48211, "sha256": "9f2c…", "etag": "\\"…\\"",
     "versionId": "23c2aa8b-…"}

The content is the store's own versions, which the bucket keeps. A manifest says where the file
was published (`file`, or `key` when the version lives under another key), so after a move or a
delete it's still found there. `publish` is shared by the files one publish made.

Labels are names for revisions (`approved`), in the file's `labels.json` beside its manifests
(labels.py). A unique one is on one revision at a time and moves; another is on as many as it's
put on, and a path pinned to it reads the newest of them.

A revision is a path: `oli/test.usda@3`, `oli/test.usda@approved`. Only the file's own name is
pinned; a folder with an `@` in its name is a folder of that name. The server resolves it, so a
client keeps the pin in the path and nothing else.

Everything here is in the store, which stays the only truth: the index has the manifests as it
has any file, and a manifest is read once and kept, as it never changes. A manifest of another
version than 2 isn't read: it's no revision.
"""

from __future__ import annotations

import asyncio
import json
import re
import secrets
from collections.abc import Callable, Mapping, Sequence
from dataclasses import dataclass
from datetime import UTC, datetime
from typing import NamedTuple

from .index import Index
from .labels import Label, Labels, is_label, labels_key, ordered, remember, revisions_folder
from .library import is_path
from .store import NEW, Conflict, Store, Stored

FORMAT = "usdcc-revision"
VERSION = 2

# A revision's number. A label begins with a letter, so it's never one.
_NUMBER = re.compile(r"[1-9][0-9]{0,8}")

# Requests to the store at once, for one publish.
AT_ONCE = 16
# Tries at the next number, when another publish took the one this one meant to.
TRIES = 8
# Manifests kept in memory. They never change, so one read is enough.
KEPT = 10_000


class RevisionRefused(Exception):
    """What can't be done, as a status, a code and a sentence for the user."""

    def __init__(self, status: int, code: str, message: str) -> None:
        super().__init__(message)
        self.status = status
        self.code = code
        self.message = message


def is_number(pin: str) -> bool:
    return bool(_NUMBER.fullmatch(pin))


def is_pin(pin: str) -> bool:
    return is_number(pin) or is_label(pin)


def iso(seconds: float) -> str:
    return datetime.fromtimestamp(seconds, UTC).isoformat(timespec="milliseconds").replace("+00:00", "Z")


def manifest_key(file: str, revision: int) -> str:
    return f"{revisions_folder(file)}/{revision}.json"


class Pinned(NamedTuple):
    """A path with a pin on its file's name: `oli/test.usda@3`."""

    file: str  # oli/test.usda
    pin: str  # 3, or approved


def split_pin(path: str) -> Pinned | None:
    """The file and the pin when the last name of `path` is pinned; None when it isn't.

    A pin is a number or a label after the last `@`, and only when what's before it is a file's
    name: one with a dot that isn't its last character. So `me@studio.txt`, `wood@2.png` and
    `v@2` are plain names, and so is a folder's: `oli@3/x.usda` is a file in the folder `oli@3`.
    """
    folder, slash, name = path.rpartition("/")
    base, at, pin = name.rpartition("@")
    if not at or not base or not is_pin(pin) or "." not in base[:-1]:
        return None
    return Pinned(f"{folder}{slash}{base}", pin)


@dataclass(frozen=True)
class Manifest:
    """One revision of one file: the store's version of it, and who published it when."""

    revision: int
    file: str  # where it was published
    time: str
    by: str
    note: str
    publish: str  # shared by the files one publish made
    size: int
    sha256: str
    etag: str
    version: str
    key: str = ""  # where the store keeps that version, when it isn't `file`

    @property
    def stored_at(self) -> str:
        return self.key or self.file

    def as_json(self) -> bytes:
        found: dict[str, object] = {
            "format": FORMAT,
            "version": VERSION,
            "revision": self.revision,
            "file": self.file,
            "time": self.time,
            "by": self.by,
            "note": self.note,
            "publish": self.publish,
            "size": self.size,
            "sha256": self.sha256,
            "etag": self.etag,
            "versionId": self.version,
        }
        if self.key and self.key != self.file:
            found["key"] = self.key
        return json.dumps(found, indent=1, ensure_ascii=False).encode()

    @classmethod
    def of_json(cls, data: bytes, revision: int) -> Manifest:
        """The manifest in `data`; ValueError when it isn't one of a file, or not revision `revision`."""
        try:
            found = json.loads(data)
        except (UnicodeDecodeError, json.JSONDecodeError) as failure:
            raise ValueError(f"revision {revision} isn't JSON") from failure
        if (
            not isinstance(found, dict)
            or found.get("format") != FORMAT
            or found.get("version") != VERSION
            or found.get("revision") != revision
        ):
            raise ValueError(f"revision {revision} isn't a file's manifest of that revision")
        file, key = str(found.get("file", "")), str(found.get("key", ""))
        if not is_path(file) or (key and not is_path(key)):
            raise ValueError(f"revision {revision} names a file that can't be one: {file!r}")
        return cls(
            revision=revision,
            file=file,
            time=str(found.get("time", "")),
            by=str(found.get("by", "")),
            note=str(found.get("note", "")),
            publish=str(found.get("publish", "")),
            size=int(found.get("size", 0)),
            sha256=str(found.get("sha256", "")),
            etag=str(found.get("etag", "")),
            version=str(found.get("versionId", "")),
            key=key,
        )

    def is_of(self, stored: Stored) -> bool:
        """Whether `stored` is the content this revision has: by its SHA-256, or its ETag without one."""
        if stored.sha256 and self.sha256:
            return stored.sha256 == self.sha256
        return stored.etag == self.etag


@dataclass(frozen=True)
class Summary:
    """A revision as a file's history shows it."""

    revision: int
    time: str
    by: str
    note: str
    publish: str
    labels: tuple[str, ...]


@dataclass(frozen=True)
class Published:
    """What one publish did: the revisions it made, and the files that hadn't changed since their last."""

    made: list[Manifest]
    unchanged: list[str]


@dataclass(frozen=True)
class Resolved:
    """A pinned path, as the revision it names has it."""

    file: str
    revision: int
    manifest: Manifest


class Revisions:
    """Publishing files, their revisions and labels, and what a pinned path is."""

    def __init__(self, store: Store, index: Index, *, clock: Callable[[], float]) -> None:
        self._store = store
        self._index = index
        self._clock = clock
        self._manifests: dict[tuple[str, str, int], Manifest] = {}
        self._labels: dict[tuple[str, str], Labels] = {}

    def forget(self, library: str, path: str) -> None:
        """Lets go of what's kept of the file `path`, or of every file under the folder `path`: it moved."""
        under = path + "/"
        for kept in (self._manifests, self._labels):
            for key in [key for key in kept if key[0] == library and (key[1] == path or key[1].startswith(under))]:
                del kept[key]

    # Publishing.

    async def publish(
        self, library: str, path: str, *, by: str, note: str, names: Sequence[str] | None = None, most: int
    ) -> Published:
        """Makes the next revision of the file `path`, or of every file directly in the folder `path`
        (those in `names` only, when given), that has changed since its last."""
        path = path.strip("/")
        if split_pin(path) is not None:
            raise RevisionRefused(400, "pinned", f"'{path}' is a revision, which is published already")
        if path and (not is_path(path) or any(name.startswith(".") for name in path.split("/"))):
            raise RevisionRefused(400, "bad_path", f"'{path}' can't be published: it's no file of the library's")
        index = self._index
        is_folder = await asyncio.to_thread(index.folder, library, path) is not None
        if not is_folder and names is not None:
            # Files just written into a new folder, which the index hasn't heard of yet.
            is_folder = await self._store.head(library, path) is None
        if not is_folder:
            if names is not None:
                raise RevisionRefused(400, "bad_request", f"'{path}' is a file: `files` names files of a folder")
            files = [path]
        elif names is not None:
            files = self._named(path, names)
        else:
            files = await self._in_folder(library, path, most)

        # As the store has them, not as the index does: it may be a moment behind, and may not
        # know a file's version or hash.
        limit = asyncio.Semaphore(AT_ONCE)

        async def stored(file: str) -> tuple[str, Stored | None, Manifest | None]:
            async with limit:
                found = await self._store.head(library, file)
                last = await self._last(library, file) if found is not None else 0
                newest = await self.manifest(library, file, last) if last else None
            return file, found, newest

        looked = await asyncio.gather(*(stored(file) for file in files))
        for file, found, _ in looked:
            if found is None and (not is_folder or names is not None):
                if await asyncio.to_thread(index.folder, library, file) is not None:
                    raise RevisionRefused(400, "not_a_file", f"'{file}' is a folder: its files are published")
                raise RevisionRefused(404, "not_found", f"The library '{library}' has no file '{file}'")
            if found is not None and not found.version:
                raise RevisionRefused(
                    409, "no_version", f"The store keeps no version of '{file}', so a revision couldn't name it"
                )
        if is_folder and names is None and not any(found for _, found, _ in looked):
            raise RevisionRefused(400, "empty", f"'{path}' has no files in it to publish")

        unchanged = sorted(file for file, found, newest in looked if found and newest and newest.is_of(found))
        changed = [(file, found) for file, found, newest in looked if found and file not in unchanged]
        publish, time = secrets.token_urlsafe(9), iso(self._clock())

        async def make(file: str, found: Stored) -> Manifest:
            async with limit:
                return await self._make(library, file, found, by=by, note=note.strip(), publish=publish, time=time)

        made = await asyncio.gather(*(make(file, found) for file, found in changed))
        return Published(sorted(made, key=lambda manifest: manifest.file), unchanged)

    @staticmethod
    def _named(folder: str, names: Sequence[str]) -> list[str]:
        if not names:
            raise RevisionRefused(400, "bad_request", "`files` names no file")
        files: list[str] = []
        for name in names:
            if "/" in name or not is_path(name) or name.startswith(".") or split_pin(name) is not None:
                raise RevisionRefused(
                    400, "bad_path", f"'{name}' can't be a file directly in '{folder}': `files` has names, not paths"
                )
            files.append(f"{folder}/{name}" if folder else name)
        if len(set(files)) != len(files):
            raise RevisionRefused(400, "bad_request", "A file is named twice")
        return files

    async def _in_folder(self, library: str, folder: str, most: int) -> list[str]:
        """The files directly in `folder` that can be published: no name with a dot first, none pinned."""
        files: list[str] = []
        after = ""
        while True:
            entries, after = await asyncio.to_thread(self._index.page, library, folder, after=after, limit=most)
            for entry in entries:
                if entry.folder or entry.name.startswith(".") or split_pin(entry.name) is not None:
                    continue
                files.append(f"{folder}/{entry.name}" if folder else entry.name)
            if len(files) > most:
                raise RevisionRefused(
                    400, "too_many", f"'{folder}' has more than {most:,} files, more than one publish takes"
                )
            if not after:
                return files

    async def _make(
        self, library: str, file: str, found: Stored, *, by: str, note: str, publish: str, time: str
    ) -> Manifest:
        """Writes the file's next revision, at the next number nobody has taken."""
        number = await self._last(library, file) + 1
        for _ in range(TRIES):
            manifest = Manifest(
                number, file, time, by, note, publish, found.size, found.sha256, found.etag, found.version
            )
            try:
                await self._store.put_small(
                    library, manifest_key(file, number), manifest.as_json(), base=NEW, content_type="application/json"
                )
            except Conflict:
                # Another publish took this number between the reading and the writing.
                number += 1
                continue
            self._keep(library, file, manifest)
            return manifest
        raise RevisionRefused(409, "busy", f"'{file}' is being published by others at the same time; try again")

    async def _last(self, library: str, file: str) -> int:
        numbers = await self.numbers(library, file)
        return numbers[0] if numbers else 0

    def _keep(self, library: str, file: str, manifest: Manifest) -> None:
        if len(self._manifests) >= KEPT:
            self._manifests.clear()
        self._manifests[(library, file, manifest.revision)] = manifest

    # Reading them.

    async def manifest(self, library: str, file: str, revision: int) -> Manifest | None:
        """Revision `revision` of the file at `file`. None when it has none, or one this server doesn't read."""
        kept = self._manifests.get((library, file, revision))
        if kept is not None:
            return kept
        found = await self._store.get_small(library, manifest_key(file, revision))
        if found is None:
            return None
        try:
            manifest = Manifest.of_json(found[0], revision)
        except ValueError:
            return None
        self._keep(library, file, manifest)
        return manifest

    async def labels(self, library: str, file: str) -> Labels:
        """The file's labels as the store has them now."""
        found = await self._store.get_small(library, labels_key(file))
        if found is None:
            return Labels()
        data, stored = found
        labels = Labels.of_json(data, stored.etag)
        self._labels[(library, file)] = labels
        return labels

    async def _labels_for_reading(self, library: str, file: str) -> Labels:
        """The labels, read again only when the index says the file has changed."""
        row = await asyncio.to_thread(self._index.get, library, labels_key(file))
        kept = self._labels.get((library, file))
        if kept is not None and row is not None and row.etag == kept.etag:
            return kept
        return await self.labels(library, file)

    async def numbers(self, library: str, file: str) -> list[int]:
        """The file's revisions, the newest first, by the store's own listing."""
        prefix = revisions_folder(file) + "/"
        found: list[int] = []
        after = ""
        while True:
            page = await self._store.list_keys(library, prefix=prefix, after=after)
            for stored in page.objects:
                name = stored.key[len(prefix) :]
                if name.endswith(".json") and is_number(name[: -len(".json")]):
                    found.append(int(name[: -len(".json")]))
            if not page.next:
                return sorted(found, reverse=True)
            after = page.next

    async def file_of(self, library: str, path: str) -> str:
        """The file whose revisions `path` asks for: the path, without its pin. A refusal for a folder."""
        path = path.strip("/")
        pinned = split_pin(path)
        file = pinned.file if pinned is not None else path
        if not file or not is_path(file):
            raise RevisionRefused(400, "bad_path", f"'{path}' can't be a file's path in a library")
        if await asyncio.to_thread(self._index.folder, library, file) is not None:
            raise RevisionRefused(400, "not_a_file", f"'{file}' is a folder: revisions are a file's")
        return file

    async def history(self, library: str, file: str) -> list[Summary]:
        """Every revision of the file, the newest first, with the labels on each. A refusal when
        there's no file at `file` and never was one with revisions."""
        numbers = await self.numbers(library, file)
        if (
            not numbers
            and await asyncio.to_thread(self._index.get, library, file) is None
            and await self._store.head(library, file) is None
        ):
            raise RevisionRefused(404, "not_found", f"The library '{library}' has no file '{file}'")
        labels = await self.labels(library, file)
        on: dict[int, list[str]] = {}
        for name, holders in labels.labels.items():
            for label in holders:
                on.setdefault(label.revision, []).append(name)
        limit = asyncio.Semaphore(AT_ONCE)

        async def one(number: int) -> Manifest | None:
            async with limit:
                return await self.manifest(library, file, number)

        manifests = await asyncio.gather(*(one(number) for number in numbers))
        return [
            Summary(m.revision, m.time, m.by, m.note, m.publish, tuple(sorted(on.get(m.revision, []))))
            for m in manifests
            if m is not None
        ]

    # Labels.

    async def put_label(
        self, library: str, file: str, name: str, revision: int, *, by: str, unique: bool
    ) -> tuple[Label, int]:
        """Puts the label `name` on `revision` of the file. A unique one comes off the revision it
        was on, which is answered with the label as it's there now; 0 when it was on none other."""
        file = file.strip("/")
        if await self.manifest(library, file, revision) is None:
            raise RevisionRefused(404, "no_revision", f"'{file}' has no revision {revision}")
        made = Label(revision, by, iso(self._clock()))
        moved_from = 0

        def put(labels: Mapping[str, tuple[Label, ...]]) -> dict[str, tuple[Label, ...]]:
            nonlocal made, moved_from
            on = labels.get(name, ())
            there = next((label for label in on if label.revision == revision), None)
            others = [label for label in on if label.revision != revision]
            moved_from = others[0].revision if unique and others else 0
            if there is not None:
                # On it already: who put it there stays.
                made = there
            return {**labels, name: ordered([made] if unique else [made, *others])}

        await self._change_labels(library, file, put, by=by)
        return made, moved_from

    async def remove_label(self, library: str, file: str, name: str, *, by: str, revision: int = 0) -> bool:
        """Takes the label off `revision` of the file, or off every revision of it without one.
        False when it wasn't there."""
        file = file.strip("/")
        had = False

        def without(labels: Mapping[str, tuple[Label, ...]]) -> dict[str, tuple[Label, ...]]:
            nonlocal had
            on = labels.get(name, ())
            left = tuple(label for label in on if revision and label.revision != revision)
            had = len(left) != len(on)
            rest = {other: holders for other, holders in labels.items() if other != name}
            return {**rest, name: left} if left else rest

        await self._change_labels(library, file, without, by=by)
        return had

    async def _change_labels(
        self,
        library: str,
        file: str,
        change: Callable[[Mapping[str, tuple[Label, ...]]], Mapping[str, tuple[Label, ...]]],
        *,
        by: str,
    ) -> None:
        for _ in range(TRIES):
            before = await self.labels(library, file)
            after = Labels(dict(change(before.labels)), by=by, time=iso(self._clock()))
            if after.labels == before.labels:
                return
            try:
                # With no label left the file stays, written with none: it says who took the last off.
                stored = await self._store.put_small(
                    library,
                    labels_key(file),
                    after.as_json(),
                    base=before.etag or NEW,
                    content_type="application/json",
                )
            except Conflict:
                continue  # someone else changed them: read again and do it on theirs
            kept = Labels(after.labels, stored.etag, after.by, after.time)
            self._labels[(library, file)] = kept
            await asyncio.to_thread(self._indexed, library, file, stored, kept)
            return
        raise RevisionRefused(409, "busy", f"The labels of '{file}' are being changed by others; try again")

    def _indexed(self, library: str, file: str, stored: Stored, labels: Labels) -> None:
        """What the server wrote, into the index at once: a folder's listing has the labels of its files."""
        remember(self._index, library, stored)
        self._index.set_labels(library, file, stored.etag, labels.revisions())

    # Pinned paths.

    async def resolve(self, library: str, path: str) -> Resolved | None:
        """What a pinned path is. None when `path` has no pin; a refusal when the pin names nothing."""
        pinned = split_pin(path)
        if pinned is None:
            return None
        if is_number(pinned.pin):
            revision = int(pinned.pin)
        else:
            labels = await self._labels_for_reading(library, pinned.file)
            # A label on several revisions reads the newest of them.
            revision = labels.newest(pinned.pin)
            if not revision:
                raise RevisionRefused(404, "no_revision", f"'{pinned.file}' has no label '{pinned.pin}'")
        manifest = await self.manifest(library, pinned.file, revision)
        if manifest is None:
            raise RevisionRefused(404, "no_revision", f"'{pinned.file}' has no revision {revision}")
        return Resolved(pinned.file, revision, manifest)
