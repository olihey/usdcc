"""Labels: the names a library has for revisions, and the labels on a file's revisions
(docs/done/REVISION_LABELS.md §3).

A library has a list of the labels it knows, in the store with everything else of it:

    .asset_info/labels.json
    {"format": "usdcc-label-list", "version": 1,
     "labels": [{"name": "review", "description": "Ready for the lead to look at", "needs": "write"},
                {"name": "approved", "unique": true, "needs": "labels", "color": "green"},
                {"name": "client", "retired": true}]}

A label that isn't on it can't be put on a revision. A unique one is on one revision of a file at
a time; another is on as many as it's put on. A library without the file has `approved`, unique.

A file's labels are beside its revisions' manifests, each name with the revisions that have it,
the newest first, and who changed the file last:

    oli/.asset_info/revisions/test.usda/labels.json
    {"format": "usdcc-labels", "version": 2,
     "changed": {"by": "lea", "time": "2026-12-15T10:02:11.000Z"},
     "labels": {"approved": [{"revision": 7, "by": "lea", "time": "2026-12-15T10:02:11.000Z"}]}}

Both are written only if they're still what was read. The store keeps every version of a file's
labels, and `changed` says whose each is: that's the record of what was taken off.
"""

from __future__ import annotations

import asyncio
import json
import re
from collections.abc import Iterable, Mapping, Sequence
from dataclasses import dataclass, field

from .index import File, Index
from .store import NEW, Conflict, Store, Stored

# What a folder keeps beside its files: metadata, thumbnails and converted files, which a
# client writes, and the revisions of its files, which only the server does.
INFO_FOLDER = ".asset_info"

LIST_FORMAT = "usdcc-label-list"
LIST_VERSION = 1
# The list of a library's labels, in the library's own folder.
LIST_KEY = f"{INFO_FOLDER}/labels.json"

LABELS_FORMAT = "usdcc-labels"
LABELS_VERSION = 2
# Where a folder keeps the revisions of its files, one folder for each file's name.
REVISIONS_FOLDER = f"{INFO_FOLDER}/revisions"
LABELS = "labels.json"

# A label begins with a letter, so it's never a revision's number.
_LABEL = re.compile(r"[a-z][a-z0-9_-]{0,63}")
# What reads as no pin at all, so no label can be called it.
RESERVED = frozenset({"newest", "latest"})
# The right a label can need, to be put on and taken off.
NEEDS = ("write", "labels", "admin")
# A color is a name, and whoever draws it picks the shade for its theme.
COLORS = ("green", "amber", "red", "blue", "grey")
# The most labels a library's list has, and the most a description is long.
MOST_LABELS = 100
MOST_DESCRIPTION = 200


class LabelRefused(Exception):
    """What can't be done with a label, as a status, a code and a sentence for the user."""

    def __init__(self, status: int, code: str, message: str) -> None:
        super().__init__(message)
        self.status = status
        self.code = code
        self.message = message


def is_label(name: str) -> bool:
    return bool(_LABEL.fullmatch(name))


def why_not_a_label(name: str) -> str:
    """Why `name` can't be a label, as a sentence; empty when it can."""
    if not is_label(name):
        return f"'{name}' can't be a label: lowercase letters, digits, '-' and '_', beginning with a letter"
    if name in RESERVED:
        return f"'{name}' can't be a label: a path pinned to it would read as the newest"
    return ""


def is_own(path: str) -> bool:
    """A path the server keeps for itself: the library's list of labels, and the revisions of files.

    The folder of the revisions is one, and so is everything under it. Nothing else in a
    `.asset_info` is: docs/in-progress/ASSET_SERVER.md §5.2.
    """
    return path == LIST_KEY or f"/{REVISIONS_FOLDER}/" in f"/{path}/"


def revisions_folder(file: str) -> str:
    """Where the revisions of `file` are kept: beside it, in its folder's `.asset_info`."""
    folder, _, name = file.rpartition("/")
    return f"{folder}/{REVISIONS_FOLDER}/{name}" if folder else f"{REVISIONS_FOLDER}/{name}"


def labels_key(file: str) -> str:
    return f"{revisions_folder(file)}/{LABELS}"


def labelled_file(key: str) -> str | None:
    """The file whose labels the key `key` holds; None when it's no file's labels."""
    middle, tail = f"/{REVISIONS_FOLDER}/", f"/{LABELS}"
    if not key.endswith(tail):
        return None
    above, found, name = ("/" + key[: -len(tail)]).rpartition(middle)
    if not found or not name or "/" in name:
        return None
    folder = above.strip("/")
    return f"{folder}/{name}" if folder else name


# The library's list.


@dataclass(frozen=True)
class Kind:
    """One label of a library's list."""

    name: str
    description: str = ""
    unique: bool = False
    needs: str = "labels"
    color: str = ""
    retired: bool = False

    def as_dict(self) -> dict[str, object]:
        found: dict[str, object] = {"name": self.name}
        if self.description:
            found["description"] = self.description
        if self.unique:
            found["unique"] = True
        found["needs"] = self.needs
        if self.color:
            found["color"] = self.color
        if self.retired:
            found["retired"] = True
        return found


# What a library has when nobody has given it a list.
DEFAULT = (Kind("approved", unique=True),)


@dataclass(frozen=True)
class LabelList:
    """A library's labels in the order they're shown, and the ETag of the file they were read from."""

    kinds: tuple[Kind, ...] = DEFAULT
    etag: str = ""  # empty when the library has no list of its own

    def get(self, name: str) -> Kind | None:
        return next((kind for kind in self.kinds if kind.name == name), None)

    def ordered(self, names: Sequence[str]) -> list[str]:
        """`names` in the list's order, then those not on it, by name."""
        place = {kind.name: at for at, kind in enumerate(self.kinds)}
        return sorted(names, key=lambda name: (place.get(name, len(place)), name))

    def as_json(self) -> bytes:
        return json.dumps(
            {"format": LIST_FORMAT, "version": LIST_VERSION, "labels": [kind.as_dict() for kind in self.kinds]},
            indent=1,
            ensure_ascii=False,
        ).encode()

    @classmethod
    def of_json(cls, data: bytes, etag: str) -> LabelList:
        """The list in `data`. An entry that can't be one is left out, as a file's edited by hand may have."""
        try:
            found = json.loads(data)
        except (UnicodeDecodeError, json.JSONDecodeError):
            found = None
        if not isinstance(found, dict) or found.get("format") != LIST_FORMAT:
            raise ValueError("the list of labels isn't one")
        kinds: list[Kind] = []
        for entry in found.get("labels") or []:
            if not isinstance(entry, dict):
                continue
            name, needs, color = (
                str(entry.get("name", "")),
                str(entry.get("needs", "labels")),
                str(entry.get("color", "")),
            )
            if why_not_a_label(name) or any(kind.name == name for kind in kinds):
                continue
            kinds.append(
                Kind(
                    name,
                    str(entry.get("description", ""))[:MOST_DESCRIPTION],
                    entry.get("unique") is True,
                    # Unknown to this server: only an admin, and no color, which is the careful reading.
                    needs if needs in NEEDS else "admin",
                    color if color in COLORS else "",
                    entry.get("retired") is True,
                )
            )
        return cls(tuple(kinds), etag)


def checked(kinds: Sequence[Kind]) -> tuple[Kind, ...]:
    """The list as it may be written; a refusal for a name, a right or a color that can't be."""
    if len(kinds) > MOST_LABELS:
        raise LabelRefused(400, "too_many", f"That's {len(kinds)} labels; a library has up to {MOST_LABELS}")
    seen: set[str] = set()
    for kind in kinds:
        refusal = why_not_a_label(kind.name)
        if refusal:
            raise LabelRefused(400, "bad_label", refusal)
        if kind.name in seen:
            raise LabelRefused(400, "bad_label", f"'{kind.name}' is on the list twice")
        seen.add(kind.name)
        if kind.needs not in NEEDS:
            raise LabelRefused(400, "bad_request", f"'{kind.needs}' isn't a right a label can need: {', '.join(NEEDS)}")
        if kind.color and kind.color not in COLORS:
            raise LabelRefused(400, "bad_color", f"'{kind.color}' isn't a label's color: {', '.join(COLORS)}")
        if len(kind.description) > MOST_DESCRIPTION:
            raise LabelRefused(
                400, "bad_request", f"The description of '{kind.name}' is longer than {MOST_DESCRIPTION} characters"
            )
    return tuple(kinds)


def remember(index: Index, library: str, stored: Stored) -> None:
    """A file the server wrote itself, into the index at once: the store's event of it comes later, or never."""
    file = File(library, stored.key, stored.size, stored.modified, stored.etag, stored.version, stored.sha256)
    index.put(file, now=stored.modified)


class LabelLists:
    """The lists of the libraries' labels, read from the store when it has another than was read."""

    def __init__(self, store: Store, index: Index) -> None:
        self._store = store
        self._index = index
        self._kept: dict[str, LabelList] = {}

    async def read(self, library: str) -> LabelList:
        """The list as the store has it now."""
        found = await self._store.get_small(library, LIST_KEY)
        if found is None:
            labels = LabelList()
        else:
            data, stored = found
            try:
                labels = LabelList.of_json(data, stored.etag)
            except ValueError:
                # Something else under that name: no label can be put on, and an admin writes a list over it.
                labels = LabelList((), stored.etag)
        self._kept[library] = labels
        return labels

    async def get(self, library: str) -> LabelList:
        """The list, read again only when the index says its file has changed."""
        kept = self._kept.get(library)
        if kept is not None:
            row = await asyncio.to_thread(self._index.get, library, LIST_KEY)
            if (row.etag if row is not None else "") == kept.etag:
                return kept
        return await self.read(library)

    async def write(self, library: str, kinds: Sequence[Kind], *, base: str) -> LabelList:
        """Writes the list, if the store's is still the one with the ETag `base` (empty for none yet).

        A refusal when it isn't, when the list can't be one, or when it takes away what revisions
        of the library still have: a label that's on one, or the sharing of one that's on two of a
        file.
        """
        wanted = checked(kinds)
        before = await self.read(library)
        if before.etag != base:
            raise LabelRefused(
                412, "changed", f"The labels of '{library}' were changed by someone else: read them again"
            )
        index = self._index
        for kind in before.kinds:
            if not any(kind.name == other.name for other in wanted) and await asyncio.to_thread(
                index.label_used, library, kind.name
            ):
                raise LabelRefused(
                    409,
                    "in_use",
                    f"'{kind.name}' is on revisions in '{library}', so it stays on the list: retire it instead",
                )
        for kind in wanted:
            was = before.get(kind.name)
            if not kind.unique or (was is not None and was.unique):
                continue
            file = await asyncio.to_thread(index.label_shared, library, kind.name)
            if file:
                raise LabelRefused(
                    409,
                    "not_unique",
                    f"'{kind.name}' is on more than one revision of '{file}': take it off the others first",
                )
        after = LabelList(wanted)
        try:
            stored = await self._store.put_small(
                library, LIST_KEY, after.as_json(), base=base or NEW, content_type="application/json"
            )
        except Conflict as taken:
            raise LabelRefused(
                412, "changed", f"The labels of '{library}' were changed by someone else: read them again"
            ) from taken
        await asyncio.to_thread(remember, index, library, stored)
        self._kept[library] = LabelList(wanted, stored.etag)
        return self._kept[library]


# A file's labels.


@dataclass(frozen=True)
class Label:
    revision: int
    by: str
    time: str


@dataclass(frozen=True)
class Labels:
    """A file's labels, and the ETag of the file they were read from: what a change is based on."""

    # Each label's revisions, the newest first.
    labels: Mapping[str, tuple[Label, ...]] = field(default_factory=dict)
    etag: str = ""  # empty when the file has no labels file yet
    # Who wrote the file last, and when.
    by: str = ""
    time: str = ""

    def newest(self, name: str) -> int:
        """The revision a path pinned to the label reads; 0 when no revision has it."""
        on = self.labels.get(name)
        return on[0].revision if on else 0

    def revisions(self) -> dict[str, list[int]]:
        return {name: [label.revision for label in on] for name, on in self.labels.items()}

    def as_json(self) -> bytes:
        return json.dumps(
            {
                "format": LABELS_FORMAT,
                "version": LABELS_VERSION,
                "changed": {"by": self.by, "time": self.time},
                "labels": {
                    name: [{"revision": label.revision, "by": label.by, "time": label.time} for label in on]
                    for name, on in sorted(self.labels.items())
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
        labels: dict[str, tuple[Label, ...]] = {}
        for name, entry in (found.get("labels") or {}).items():
            # Version 1 has one revision for a label, where version 2 has a list of them.
            entries = entry if isinstance(entry, list) else [entry]
            on = {
                int(one.get("revision", 0)): Label(
                    int(one.get("revision", 0)), str(one.get("by", "")), str(one.get("time", ""))
                )
                for one in entries
                if isinstance(one, dict)
            }
            on.pop(0, None)
            if on and is_label(str(name)):
                labels[str(name)] = ordered(on.values())
        changed = found.get("changed")
        changed = changed if isinstance(changed, dict) else {}
        return cls(labels, etag, str(changed.get("by", "")), str(changed.get("time", "")))


def ordered(labels: Iterable[Label]) -> tuple[Label, ...]:
    """A label's revisions as they're kept: the newest first."""
    return tuple(sorted(labels, key=lambda label: label.revision, reverse=True))
