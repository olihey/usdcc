"""Revisions: an item's files as someone published them, kept in the store (docs/ASSET_SERVER.md §6).

Publishing is a deliberate step (decided 2026-12-12, §16 #1): a save changes the newest, the
plain keys, and nothing else. A revision is made when someone publishes an item, and is a
manifest of its files as they were then, each with the store's version:

    Props/Crate/.asset_info/revisions/12.json
    {"format": "usdcc-revision", "version": 1, "revision": 12, "item": "Props/Crate",
     "time": "2026-12-12T14:03:11.000Z", "by": "anna", "note": "darker varnish",
     "files": {"Crate.usd": {"size": 48211, "sha256": "9f2c…", "etag": "\\"…\\"",
                             "time": "…", "versionId": "23c2aa8b-…"}}}

The content is the store's own versions, which the bucket keeps: a texture that didn't change
between two revisions is one version that both manifests name. A manifest says which item
published it, so after a move its files are still found under the keys they were published at.

Labels are names for a revision that can move (`approved`), in the item's
`.asset_info/revisions/labels.json`, written only if it's still what was read.

A revision is a path: `Props/Crate@12/Crate.usd`, `Props/Crate@approved/Crate.usd`. The server
resolves it, so a client keeps the pin in the path and nothing else.

Everything here is in the store, which stays the only truth: the index has the manifests as it
has any file, and a manifest is read once and kept, as it never changes.
"""

from __future__ import annotations

import asyncio
import json
import re
from collections.abc import Callable, Mapping
from dataclasses import dataclass, field
from datetime import UTC, datetime

from .index import File, Index
from .library import is_path
from .store import NEW, Conflict, Store

FORMAT = "usdcc-revision"
LABELS_FORMAT = "usdcc-labels"
# Where an item keeps its revisions, inside it.
FOLDER = ".asset_info/revisions"
LABELS = "labels.json"

# A revision's number, and a label: a label begins with a letter, so it's never a number.
_NUMBER = re.compile(r"[1-9][0-9]{0,8}")
_LABEL = re.compile(r"[a-z][a-z0-9_-]{0,63}")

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


def is_label(name: str) -> bool:
    return bool(_LABEL.fullmatch(name))


def is_pin(pin: str) -> bool:
    return is_number(pin) or is_label(pin)


def iso(seconds: float) -> str:
    return datetime.fromtimestamp(seconds, UTC).isoformat(timespec="milliseconds").replace("+00:00", "Z")


def manifest_key(item: str, revision: int) -> str:
    return f"{item}/{FOLDER}/{revision}.json"


def labels_key(item: str) -> str:
    return f"{item}/{FOLDER}/{LABELS}"


@dataclass(frozen=True)
class Pinned:
    """A path with a pin in it: `Props/Crate@12/textures/wood.png`."""

    item: str  # Props/Crate
    pin: str  # 12, or approved
    inside: str  # textures/wood.png; empty for the item's own folder


def split_pin(path: str) -> Pinned | None:
    """The item, pin and path inside it when a folder of `path` is pinned; None when none is.

    The pin is on a folder, never on the file's own name, and is a number or a label. A name with
    an `@` that isn't followed by one (`me@studio.txt`) is no pin.
    """
    names = path.split("/")
    for depth, name in enumerate(names):
        base, at, pin = name.rpartition("@")
        if not at or not base or not is_pin(pin):
            continue
        # A file's own name is never pinned: `wood@2.png` is a file.
        if depth == len(names) - 1 and "." in pin:
            continue
        item = "/".join([*names[:depth], base])
        return Pinned(item, pin, "/".join(names[depth + 1 :]))
    return None


@dataclass(frozen=True)
class PublishedFile:
    """One file of a revision, as the store had it when it was published."""

    size: int
    sha256: str
    etag: str
    time: str
    version: str
    key: str  # where the store keeps that version: the item's key when it was published


@dataclass(frozen=True)
class Manifest:
    revision: int
    item: str  # where it was published
    time: str
    by: str
    note: str
    files: Mapping[str, PublishedFile] = field(default_factory=dict)

    def as_json(self) -> bytes:
        return json.dumps(
            {
                "format": FORMAT,
                "version": 1,
                "revision": self.revision,
                "item": self.item,
                "time": self.time,
                "by": self.by,
                "note": self.note,
                "files": {
                    path: {
                        "size": file.size,
                        "sha256": file.sha256,
                        "etag": file.etag,
                        "time": file.time,
                        "versionId": file.version,
                    }
                    for path, file in sorted(self.files.items())
                },
            },
            indent=1,
            ensure_ascii=False,
        ).encode()

    @classmethod
    def of_json(cls, data: bytes, revision: int) -> Manifest:
        """The manifest in `data`; ValueError when it isn't one, or not revision `revision`."""
        try:
            found = json.loads(data)
        except (UnicodeDecodeError, json.JSONDecodeError) as failure:
            raise ValueError(f"revision {revision} isn't JSON") from failure
        if not isinstance(found, dict) or found.get("format") != FORMAT or found.get("revision") != revision:
            raise ValueError(f"revision {revision} isn't a manifest of that revision")
        item = str(found.get("item", ""))
        files: dict[str, PublishedFile] = {}
        for path, file in (found.get("files") or {}).items():
            if not isinstance(file, dict) or not is_path(path):
                raise ValueError(f"revision {revision} names a file that can't be one: {path!r}")
            files[path] = PublishedFile(
                size=int(file.get("size", 0)),
                sha256=str(file.get("sha256", "")),
                etag=str(file.get("etag", "")),
                time=str(file.get("time", "")),
                version=str(file.get("versionId", "")),
                key=str(file.get("key", "")) or f"{item}/{path}",
            )
        return cls(
            revision, item, str(found.get("time", "")), str(found.get("by", "")), str(found.get("note", "")), files
        )


@dataclass(frozen=True)
class Label:
    revision: int
    by: str
    time: str


@dataclass(frozen=True)
class Labels:
    """An item's labels, and the ETag of the file they were read from: what a change is based on."""

    labels: Mapping[str, Label] = field(default_factory=dict)
    etag: str = ""  # empty when the item has no labels file yet

    def as_json(self) -> bytes:
        return json.dumps(
            {
                "format": LABELS_FORMAT,
                "version": 1,
                "labels": {
                    name: {"revision": label.revision, "by": label.by, "time": label.time}
                    for name, label in sorted(self.labels.items())
                },
            },
            indent=1,
            ensure_ascii=False,
        ).encode()

    @classmethod
    def of_json(cls, data: bytes, etag: str) -> Labels:
        try:
            found = json.loads(data)
        except (UnicodeDecodeError, json.JSONDecodeError):
            found = None
        if not isinstance(found, dict) or found.get("format") != LABELS_FORMAT:
            raise ValueError("the labels file isn't one")
        labels = {
            str(name): Label(int(label.get("revision", 0)), str(label.get("by", "")), str(label.get("time", "")))
            for name, label in (found.get("labels") or {}).items()
            if isinstance(label, dict) and is_label(str(name))
        }
        return cls(labels, etag)


@dataclass(frozen=True)
class Summary:
    """A revision as a list of them shows it."""

    revision: int
    time: str
    by: str
    note: str
    files: int
    labels: tuple[str, ...]


@dataclass(frozen=True)
class Resolved:
    """A pinned path, as the revision it names has it."""

    item: str
    revision: int
    inside: str
    manifest: Manifest

    def file(self) -> PublishedFile | None:
        return self.manifest.files.get(self.inside) if self.inside else None

    def is_folder(self) -> bool:
        """Whether the path is the item's own folder or a folder in the revision."""
        if not self.inside:
            return True
        prefix = self.inside + "/"
        return any(path.startswith(prefix) for path in self.manifest.files)

    def below(self) -> list[tuple[str, PublishedFile]]:
        """The files in the path's folder and under it, by path inside the item."""
        prefix = self.inside + "/" if self.inside else ""
        return sorted((path, file) for path, file in self.manifest.files.items() if path.startswith(prefix))


class Revisions:
    """Publishing an item, its revisions and labels, and what a pinned path is."""

    def __init__(self, store: Store, index: Index, *, clock: Callable[[], float]) -> None:
        self._store = store
        self._index = index
        self._clock = clock
        self._manifests: dict[tuple[str, str, int], Manifest] = {}
        self._labels: dict[tuple[str, str], Labels] = {}

    # What an item is.

    async def _check_item(self, library: str, item: str) -> None:
        """A refusal when `item` can't have revisions: no folder, the server's own, or in or around another."""
        if not item or not is_path(item):
            raise RevisionRefused(400, "bad_path", f"'{item}' can't be an item's path in a library")
        if any(name.startswith(".") for name in item.split("/")):
            raise RevisionRefused(400, "bad_path", f"'{item}' is in a folder the server keeps for itself")
        if any("@" in name for name in item.split("/")):
            raise RevisionRefused(
                400, "bad_path", f"'{item}': an item's path has no '@', which is what pins a revision in a path"
            )
        index = self._index
        if await asyncio.to_thread(index.folder, library, item) is None:
            if await asyncio.to_thread(index.get, library, item) is not None:
                raise RevisionRefused(
                    400, "not_a_folder", f"'{item}' is a file: an item that has revisions is a folder"
                )
            raise RevisionRefused(404, "not_found", f"The library '{library}' has no folder '{item}'")
        names = item.split("/")
        for depth in range(1, len(names)):
            above = "/".join(names[:depth])
            if await self._has_revisions(library, above):
                raise RevisionRefused(
                    409, "in_an_item", f"'{item}' is inside '{above}', which has revisions: items don't nest"
                )

    async def _has_revisions(self, library: str, item: str) -> bool:
        return await asyncio.to_thread(self._index.folder, library, f"{item}/{FOLDER}") is not None

    # Publishing.

    async def publish(self, library: str, item: str, *, by: str, note: str, most: int) -> Manifest:
        """Makes the next revision of `item` from its files as the store has them now."""
        item = item.strip("/")
        await self._check_item(library, item)
        below = await asyncio.to_thread(self._index.below, library, item, most=most)
        if below is None:
            raise RevisionRefused(
                400, "too_many", f"'{item}' has more than {most:,} files, more than one revision takes"
            )
        inside = len(item) + 1
        files: list[File] = []
        for row in below:
            relative = row.path[inside:]
            # Its own .asset_info, and any other folder or file whose name begins with a dot, is
            # the server's or the browser's: not content.
            if not any(name.startswith(".") for name in relative.split("/")):
                files.append(row)
            elif f"/{FOLDER}/" in relative:
                folder = relative[: relative.index(f"/{FOLDER}/")]
                raise RevisionRefused(
                    409, "has_items", f"'{item}' has '{item}/{folder}' in it, which has revisions: items don't nest"
                )
        if not files:
            raise RevisionRefused(400, "empty", f"'{item}' has no files to publish")

        # As the store has them, not as the index does: it may be a moment behind, and may not
        # know a file's version or hash.
        limit = asyncio.Semaphore(AT_ONCE)

        async def stored(row: File) -> tuple[str, PublishedFile] | None:
            async with limit:
                found = await self._store.head(library, row.path)
            if found is None:
                return None
            return row.path[inside:], PublishedFile(
                size=found.size,
                sha256=found.sha256,
                etag=found.etag,
                time=iso(found.modified),
                version=found.version,
                key=row.path,
            )

        published = dict(entry for entry in await asyncio.gather(*(stored(row) for row in files)) if entry)
        if not published:
            raise RevisionRefused(400, "empty", f"'{item}' has no files to publish")
        unversioned = sorted(path for path, file in published.items() if not file.version)
        if unversioned:
            raise RevisionRefused(
                409,
                "no_version",
                f"The store keeps no version of '{item}/{unversioned[0]}', so a revision couldn't name it",
            )

        number = await self._last(library, item) + 1
        for _ in range(TRIES):
            manifest = Manifest(number, item, iso(self._clock()), by, note.strip(), published)
            try:
                await self._store.put_small(
                    library, manifest_key(item, number), manifest.as_json(), base=NEW, content_type="application/json"
                )
            except Conflict:
                # Another publish took this number between the reading and the writing.
                number += 1
                continue
            self._keep(library, manifest)
            return manifest
        raise RevisionRefused(409, "busy", f"'{item}' is being published by others at the same time; try again")

    async def _last(self, library: str, item: str) -> int:
        """The newest revision's number, by the store's own listing."""
        prefix = f"{item}/{FOLDER}/"
        last, after = 0, ""
        while True:
            page = await self._store.list_keys(library, prefix=prefix, after=after)
            for found in page.objects:
                name = found.key[len(prefix) :]
                if name.endswith(".json") and is_number(name[: -len(".json")]):
                    last = max(last, int(name[: -len(".json")]))
            if not page.next:
                return last
            after = page.next

    def _keep(self, library: str, manifest: Manifest) -> None:
        if len(self._manifests) >= KEPT:
            self._manifests.clear()
        self._manifests[(library, manifest.item, manifest.revision)] = manifest

    # Reading them.

    async def manifest(self, library: str, item: str, revision: int) -> Manifest | None:
        kept = self._manifests.get((library, item, revision))
        if kept is not None:
            return kept
        found = await self._store.get_small(library, manifest_key(item, revision))
        if found is None:
            return None
        manifest = Manifest.of_json(found[0], revision)
        # Moved since: kept under where it is now, its files where they were published.
        if manifest.item != item:
            manifest = Manifest(manifest.revision, item, manifest.time, manifest.by, manifest.note, manifest.files)
        self._manifests[(library, item, revision)] = manifest
        return manifest

    async def labels(self, library: str, item: str) -> Labels:
        """The item's labels as the store has them now."""
        found = await self._store.get_small(library, labels_key(item))
        if found is None:
            return Labels()
        data, stored = found
        labels = Labels.of_json(data, stored.etag)
        self._labels[(library, item)] = labels
        return labels

    async def _labels_for_reading(self, library: str, item: str) -> Labels:
        """The labels, read again only when the index says the file has changed."""
        row = await asyncio.to_thread(self._index.get, library, labels_key(item))
        kept = self._labels.get((library, item))
        if kept is not None and row is not None and row.etag == kept.etag:
            return kept
        return await self.labels(library, item)

    async def numbers(self, library: str, item: str) -> list[int]:
        """The item's revisions, the newest first."""
        prefix = f"{item}/{FOLDER}/"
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

    async def item_of(self, library: str, path: str) -> str:
        """The item `path` is in, or is: the one its pin names, else the folder above it that has
        revisions. One in no item is its own folder, a file's being the folder it's in: what would be
        published. A refusal when there's nothing at `path`."""
        path = path.strip("/")
        pinned = split_pin(path)
        if pinned is not None:
            return pinned.item
        names = path.split("/") if path else []
        for depth in range(1, len(names) + 1):
            above = "/".join(names[:depth])
            if await self._has_revisions(library, above):
                return above
        if not path or await asyncio.to_thread(self._index.folder, library, path) is not None:
            return path
        if await asyncio.to_thread(self._index.get, library, path) is not None:
            return "/".join(names[:-1])
        raise RevisionRefused(404, "not_found", f"The library '{library}' has nothing at '{path}'")

    async def history(self, library: str, item: str) -> list[Summary]:
        """Every revision of the item, the newest first, with the labels on each."""
        item = item.strip("/")
        if not item or not is_path(item):
            raise RevisionRefused(400, "bad_path", f"'{item}' can't be an item's path in a library")
        numbers = await self.numbers(library, item)
        if not numbers and await asyncio.to_thread(self._index.folder, library, item) is None:
            raise RevisionRefused(404, "not_found", f"The library '{library}' has no folder '{item}'")
        labels = await self.labels(library, item)
        on: dict[int, list[str]] = {}
        for name, label in labels.labels.items():
            on.setdefault(label.revision, []).append(name)
        limit = asyncio.Semaphore(AT_ONCE)

        async def one(number: int) -> Manifest | None:
            async with limit:
                return await self.manifest(library, item, number)

        manifests = await asyncio.gather(*(one(number) for number in numbers))
        return [
            Summary(m.revision, m.time, m.by, m.note, len(m.files), tuple(sorted(on.get(m.revision, []))))
            for m in manifests
            if m is not None
        ]

    # Labels.

    async def set_label(self, library: str, item: str, name: str, revision: int, *, by: str) -> Label:
        """Puts the label `name` on `revision`, wherever it was before."""
        item = item.strip("/")
        if not is_label(name):
            raise RevisionRefused(
                400,
                "bad_label",
                f"'{name}' can't be a label: lowercase letters, digits, '-' and '_', beginning with a letter",
            )
        if await self.manifest(library, item, revision) is None:
            raise RevisionRefused(404, "no_revision", f"'{item}' has no revision {revision}")
        label = Label(revision, by, iso(self._clock()))
        await self._change_labels(library, item, lambda labels: {**labels, name: label})
        return label

    async def remove_label(self, library: str, item: str, name: str) -> bool:
        """Takes the label away. False when the item had none of that name."""
        item = item.strip("/")
        had = False

        def without(labels: Mapping[str, Label]) -> dict[str, Label]:
            nonlocal had
            had = name in labels
            return {other: label for other, label in labels.items() if other != name}

        await self._change_labels(library, item, without)
        return had

    async def _change_labels(
        self, library: str, item: str, change: Callable[[Mapping[str, Label]], Mapping[str, Label]]
    ) -> None:
        for _ in range(TRIES):
            before = await self.labels(library, item)
            after = Labels(dict(change(before.labels)))
            if after.labels == before.labels:
                return
            try:
                stored = await self._store.put_small(
                    library,
                    labels_key(item),
                    after.as_json(),
                    base=before.etag or NEW,
                    content_type="application/json",
                )
            except Conflict:
                continue  # someone else changed them: read again and do it on theirs
            self._labels[(library, item)] = Labels(after.labels, stored.etag)
            return
        raise RevisionRefused(409, "busy", f"The labels of '{item}' are being changed by others; try again")

    # Pinned paths.

    async def resolve(self, library: str, path: str) -> Resolved | None:
        """What a pinned path is. None when `path` has no pin; a refusal when the pin names nothing."""
        pinned = split_pin(path)
        if pinned is None:
            return None
        if is_number(pinned.pin):
            revision = int(pinned.pin)
        else:
            labels = await self._labels_for_reading(library, pinned.item)
            label = labels.labels.get(pinned.pin)
            if label is None:
                raise RevisionRefused(404, "no_revision", f"'{pinned.item}' has no label '{pinned.pin}'")
            revision = label.revision
        manifest = await self.manifest(library, pinned.item, revision)
        if manifest is None:
            raise RevisionRefused(404, "no_revision", f"'{pinned.item}' has no revision {revision}")
        return Resolved(pinned.item, revision, pinned.inside, manifest)
