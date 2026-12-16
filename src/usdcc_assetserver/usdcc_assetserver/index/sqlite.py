"""The index in one SQLite file.

    files        the newest version of every file, by library and path
    folders      every folder a file is under, with how many are in it and below it
    seen_events  per file, the last of the store's events applied and when
    labels       per file, each label on each revision that has it
    labelled     per file, the ETag of the labels file its labels were read from
    state        the schema's version, the scans

Nothing here is the truth: the store is. A file of another schema is emptied and scanned again.

One connection behind a lock, for calls from the server's threads. Names sort as their UTF-8
bytes, which is how the store sorts keys.
"""

from __future__ import annotations

import sqlite3
import threading
from collections.abc import Iterator, Mapping, Sequence
from contextlib import contextmanager
from pathlib import Path

from ..labels import LABELS, REVISIONS_FOLDER, labelled_file
from . import Entry, File, Folder, split

SCHEMA = "3"

_TABLES = """
CREATE TABLE state (name TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;
CREATE TABLE files (
    library TEXT NOT NULL, path TEXT NOT NULL, folder TEXT NOT NULL, name TEXT NOT NULL,
    size INTEGER NOT NULL, time REAL NOT NULL, etag TEXT NOT NULL, version TEXT NOT NULL, sha256 TEXT NOT NULL,
    touched INTEGER NOT NULL,
    PRIMARY KEY (library, path)) WITHOUT ROWID;
CREATE INDEX files_in_folder ON files (library, folder, name);
CREATE TABLE folders (
    library TEXT NOT NULL, path TEXT NOT NULL, parent TEXT, name TEXT NOT NULL,
    direct INTEGER NOT NULL, under INTEGER NOT NULL, shown INTEGER NOT NULL,
    PRIMARY KEY (library, path)) WITHOUT ROWID;
CREATE INDEX folders_in_folder ON folders (library, parent, name);
CREATE TABLE seen_events (
    library TEXT NOT NULL, path TEXT NOT NULL, sequencer TEXT NOT NULL, time REAL NOT NULL,
    PRIMARY KEY (library, path)) WITHOUT ROWID;
CREATE TABLE labels (
    library TEXT NOT NULL, file TEXT NOT NULL, folder TEXT NOT NULL, name TEXT NOT NULL,
    label TEXT NOT NULL, revision INTEGER NOT NULL,
    PRIMARY KEY (library, file, label, revision)) WITHOUT ROWID;
CREATE INDEX labels_in_folder ON labels (library, folder, name, label);
CREATE INDEX labels_by_label ON labels (library, label, file);
CREATE TABLE labelled (
    library TEXT NOT NULL, file TEXT NOT NULL, etag TEXT NOT NULL,
    PRIMARY KEY (library, file)) WITHOUT ROWID;
"""

_FILE = "library, path, size, time, etag, version, sha256"


def _later(sequencer: str, than: str) -> bool:
    """Whether one event of a key came after another, by the store's sequencers: numbers in hex."""
    width = max(len(sequencer), len(than))
    return sequencer.upper().rjust(width, "0") > than.upper().rjust(width, "0")


def _chain(folder: str) -> list[tuple[str, str | None, str]]:
    """The folder and every folder above it, each as (path, parent, name), up to the library's own."""
    chain: list[tuple[str, str | None, str]] = []
    while folder:
        parent, name = split(folder)
        chain.append((folder, parent, name))
        folder = parent
    chain.append(("", None, ""))
    return chain


def _token(entry: Entry) -> str:
    return ("0" if entry.folder else "1") + entry.name


class SqliteIndex:
    def __init__(self, path: str | Path) -> None:
        """`path` is the file; ":memory:" for one that goes with the process."""
        self._lock = threading.Lock()
        self._db = sqlite3.connect(str(path), timeout=30.0, check_same_thread=False, isolation_level=None)
        self._db.execute("PRAGMA journal_mode=WAL")
        self._db.execute("PRAGMA synchronous=NORMAL")
        with self._change():
            found = {row[0] for row in self._db.execute("SELECT name FROM sqlite_master WHERE type = 'table'")}
            schema = self._state("schema") if "state" in found else ""
            if schema != SCHEMA:
                for table in found:
                    self._db.execute(f'DROP TABLE "{table}"')
                for statement in _TABLES.split(";"):
                    if statement.strip():
                        self._db.execute(statement)
                self._set_state("schema", SCHEMA)

    def close(self) -> None:
        with self._lock:
            self._db.close()

    @contextmanager
    def _change(self) -> Iterator[None]:
        """One change, whole or not at all."""
        with self._lock:
            self._db.execute("BEGIN IMMEDIATE")
            try:
                yield
            except BaseException:
                self._db.execute("ROLLBACK")
                raise
            self._db.execute("COMMIT")

    def _state(self, name: str) -> str:
        row = self._db.execute("SELECT value FROM state WHERE name = ?", (name,)).fetchone()
        return row[0] if row else ""

    def _set_state(self, name: str, value: str) -> None:
        self._db.execute(
            "INSERT INTO state (name, value) VALUES (?, ?) ON CONFLICT (name) DO UPDATE SET value = excluded.value",
            (name, value),
        )

    # Reading.

    def get(self, library: str, path: str) -> File | None:
        with self._lock:
            row = self._db.execute(
                f"SELECT {_FILE} FROM files WHERE library = ? AND path = ?",
                (library, path),
            ).fetchone()
        return File(*row) if row else None

    def folder(self, library: str, path: str) -> Folder | None:
        with self._lock:
            row = self._db.execute(
                "SELECT direct, under, shown FROM folders WHERE library = ? AND path = ?", (library, path)
            ).fetchone()
        if row and (row[1] > 0 or not path):
            return Folder(library, path, *row)
        return None if path else Folder(library, "", 0, 0)

    def page(
        self, library: str, folder: str, *, after: str = "", limit: int = 1000, hidden: bool = False, label: str = ""
    ) -> tuple[list[Entry], str]:
        # In the order (name, folder before file): a page is "what's after this one", whatever
        # the page's number, so the last page of a hundred costs what the first does.
        name, was_folder = "", True
        if after:
            if after[0] not in "01":
                raise ValueError("That isn't a place in a listing")
            name, was_folder = after[1:], after[0] == "0"
        # A folder that only has the revisions of files that are gone isn't there to see.
        shown = "" if hidden else " AND substr(name, 1, 1) != '.' AND shown > 0"
        # A file may have the name of the folder just listed; a folder of that name is behind us.
        files_from = "name >= ?" if after and was_folder else "name > ?"
        asked: tuple[object, ...] = (library, folder, name)
        if label:
            files_from += (
                " AND EXISTS (SELECT 1 FROM labels WHERE labels.library = files.library"
                " AND labels.file = files.path AND labels.label = ?)"
            )
            asked += (label,)
        with self._lock:
            folders = self._db.execute(
                "SELECT name FROM folders WHERE library = ? AND parent = ? AND under > 0 AND name > ?"
                f"{shown} ORDER BY name LIMIT ?",
                (library, folder, name, limit + 1),
            ).fetchall()
            files = self._db.execute(
                f"SELECT {_FILE} FROM files WHERE library = ? AND folder = ? AND {files_from} ORDER BY name LIMIT ?",
                (*asked, limit + 1),
            ).fetchall()
        found = [Entry(row[0], True) for row in folders]
        found += [Entry(split(row[1])[1], False, File(*row)) for row in files]
        found.sort(key=lambda entry: (entry.name.encode(), not entry.folder))
        page = found[:limit]
        return page, _token(page[-1]) if len(found) > limit else ""

    def below(self, library: str, folder: str, *, most: int) -> list[File] | None:
        with self._lock:
            if folder:
                # Every folder under it sorts between "folder/" and "folder0", the character after "/".
                rows = self._db.execute(
                    f"SELECT {_FILE} FROM files WHERE library = ? AND (folder = ? OR (folder >= ? AND folder < ?))"
                    " ORDER BY path LIMIT ?",
                    (library, folder, folder + "/", folder + "0", most + 1),
                ).fetchall()
            else:
                rows = self._db.execute(
                    f"SELECT {_FILE} FROM files WHERE library = ? ORDER BY path LIMIT ?",
                    (library, most + 1),
                ).fetchall()
        return None if len(rows) > most else [File(*row) for row in rows]

    def count(self, library: str) -> int:
        with self._lock:
            return self._db.execute("SELECT COUNT(*) FROM files WHERE library = ?", (library,)).fetchone()[0]

    # Labels.

    def set_labels(self, library: str, file: str, etag: str, labels: Mapping[str, Sequence[int]]) -> None:
        folder, name = split(file)
        with self._change():
            self._db.execute("DELETE FROM labels WHERE library = ? AND file = ?", (library, file))
            self._db.execute("DELETE FROM labelled WHERE library = ? AND file = ?", (library, file))
            if not etag:
                return
            self._db.execute("INSERT INTO labelled (library, file, etag) VALUES (?, ?, ?)", (library, file, etag))
            self._db.executemany(
                "INSERT OR IGNORE INTO labels (library, file, folder, name, label, revision) VALUES (?, ?, ?, ?, ?, ?)",
                [(library, file, folder, name, label, revision) for label, on in labels.items() for revision in on],
            )

    def labels_in(self, library: str, folder: str, first: str, last: str) -> dict[str, dict[str, int]]:
        with self._lock:
            rows = self._db.execute(
                "SELECT name, label, MAX(revision) FROM labels WHERE library = ? AND folder = ?"
                " AND name >= ? AND name <= ? GROUP BY name, label",
                (library, folder, first, last),
            ).fetchall()
        found: dict[str, dict[str, int]] = {}
        for name, label, revision in rows:
            found.setdefault(name, {})[label] = revision
        return found

    def stale_labels(self, library: str) -> list[tuple[str, str]]:
        with self._lock:
            # A file's labels are at <folder>/.asset_info/revisions/<name>/labels.json.
            stored = self._db.execute(
                "SELECT path, etag FROM files WHERE library = ? AND name = ? AND folder LIKE ?",
                (library, LABELS, f"%{REVISIONS_FOLDER}/%"),
            ).fetchall()
            read = dict(self._db.execute("SELECT file, etag FROM labelled WHERE library = ?", (library,)).fetchall())
        now = {file: etag for path, etag in stored if (file := labelled_file(path)) is not None}
        stale = [(file, etag) for file, etag in now.items() if read.get(file) != etag]
        return sorted(stale + [(file, "") for file in read if file not in now])

    def label_used(self, library: str, label: str) -> bool:
        with self._lock:
            row = self._db.execute(
                "SELECT 1 FROM labels WHERE library = ? AND label = ? LIMIT 1", (library, label)
            ).fetchone()
        return row is not None

    def label_shared(self, library: str, label: str) -> str:
        with self._lock:
            row = self._db.execute(
                "SELECT file FROM labels WHERE library = ? AND label = ? GROUP BY file HAVING COUNT(*) > 1"
                " ORDER BY file LIMIT 1",
                (library, label),
            ).fetchone()
        return row[0] if row else ""

    # The store's events.

    def put(self, file: File, *, sequencer: str = "", now: float = 0.0) -> bool:
        with self._change():
            if not self._admit(file.library, file.path, sequencer, now):
                return False
            self._write(file, int(self._state("generation") or 0))
        return True

    def remove(self, library: str, path: str, *, sequencer: str = "", now: float = 0.0) -> bool:
        with self._change():
            if not self._admit(library, path, sequencer, now):
                return False
            self._drop(library, path)
        return True

    def fill_sha256(self, library: str, path: str, etag: str, sha256: str) -> None:
        with self._change():
            self._db.execute(
                "UPDATE files SET sha256 = ? WHERE library = ? AND path = ? AND etag = ? AND sha256 = ''",
                (sha256, library, path, etag),
            )

    def forget_events(self, before: float) -> None:
        with self._change():
            self._db.execute("DELETE FROM seen_events WHERE time < ?", (before,))

    def _admit(self, library: str, path: str, sequencer: str, now: float) -> bool:
        """Whether this event is news of the file, and if so remembers it."""
        row = self._db.execute(
            "SELECT sequencer FROM seen_events WHERE library = ? AND path = ?", (library, path)
        ).fetchone()
        last = row[0] if row else ""
        if sequencer and last and not _later(sequencer, last):
            return False
        self._db.execute(
            "INSERT INTO seen_events (library, path, sequencer, time) VALUES (?, ?, ?, ?)"
            " ON CONFLICT (library, path) DO UPDATE SET sequencer = excluded.sequencer, time = excluded.time",
            (library, path, sequencer or last, now),
        )
        return True

    def _write(self, file: File, touched: int) -> bool:
        """The file's row, made or changed. True when it's new."""
        folder, name = split(file.path)
        known = self._db.execute(
            "SELECT 1 FROM files WHERE library = ? AND path = ?", (file.library, file.path)
        ).fetchone()
        self._db.execute(
            "INSERT INTO files (library, path, folder, name, size, time, etag, version, sha256, touched)"
            " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"
            " ON CONFLICT (library, path) DO UPDATE SET size = excluded.size, time = excluded.time,"
            " etag = excluded.etag, version = excluded.version, sha256 = excluded.sha256, touched = excluded.touched",
            (
                file.library,
                file.path,
                folder,
                name,
                file.size,
                file.time,
                file.etag,
                file.version,
                file.sha256,
                touched,
            ),
        )
        if not known:
            self._counted(file.library, folder, 1)
        return not known

    def _drop(self, library: str, path: str) -> None:
        gone = self._db.execute("DELETE FROM files WHERE library = ? AND path = ?", (library, path)).rowcount
        if gone:
            self._counted(library, split(path)[0], -1)

    def _counted(self, library: str, folder: str, by: int) -> None:
        """One file more or less in `folder`: its count, and that of every folder above it."""
        seen = by
        for path, parent, name in _chain(folder):
            direct = by if path == folder else 0
            if by > 0:
                self._db.execute(
                    "INSERT INTO folders (library, path, parent, name, direct, under, shown)"
                    " VALUES (?, ?, ?, ?, ?, ?, ?)"
                    " ON CONFLICT (library, path) DO UPDATE SET direct = direct + excluded.direct,"
                    " under = under + excluded.under, shown = shown + excluded.shown",
                    (library, path, parent, name, direct, by, seen),
                )
            else:
                self._db.execute(
                    "UPDATE folders SET direct = direct + ?, under = under + ?, shown = shown + ?"
                    " WHERE library = ? AND path = ?",
                    (direct, by, seen, library, path),
                )
            if name.startswith("."):
                # To the folders above, what's in this one is hidden.
                seen = 0
        if by < 0:
            self._db.execute("DELETE FROM folders WHERE library = ? AND under <= 0", (library,))

    # A scan.

    def begin_scan(self, library: str, now: float) -> int:
        with self._change():
            # Read from the file and not kept here: `usdcc-assetserver scan` is another process.
            scan = int(self._state("generation") or 0) + 1
            self._set_state("generation", str(scan))
            self._set_state(f"scan-began:{library}", repr(now))
        return scan

    def scan_page(self, library: str, scan: int, files: Sequence[File]) -> tuple[int, int]:
        added = changed = 0
        with self._change():
            began = float(self._state(f"scan-began:{library}") or 0)
            for file in files:
                # An event since the scan began knows better than a listing that's seconds old.
                told = self._db.execute(
                    "SELECT 1 FROM seen_events WHERE library = ? AND path = ? AND time >= ?",
                    (library, file.path, began),
                ).fetchone()
                if told:
                    continue
                row = self._db.execute(
                    "SELECT size, etag FROM files WHERE library = ? AND path = ?", (library, file.path)
                ).fetchone()
                if row and row[0] == file.size and row[1] == file.etag:
                    # The same content: what an event said of its version and hash still holds.
                    self._db.execute(
                        "UPDATE files SET touched = ? WHERE library = ? AND path = ?", (scan, library, file.path)
                    )
                elif self._write(file, scan):
                    added += 1
                else:
                    changed += 1
        return added, changed

    def end_scan(self, library: str, scan: int, now: float) -> int:
        with self._change():
            began = float(self._state(f"scan-began:{library}") or 0)
            # What the scan didn't see, except what an event has told of since it began: a
            # page leaves such a file as the event said, and so must this.
            gone = self._db.execute(
                "SELECT path FROM files WHERE library = ? AND touched < ? AND NOT EXISTS ("
                "SELECT 1 FROM seen_events AS told WHERE told.library = files.library AND told.path = files.path"
                " AND told.time >= ?)",
                (library, scan, began),
            ).fetchall()
            for (path,) in gone:
                self._drop(library, path)
            self._set_state(f"scanned:{library}", repr(now))
        return len(gone)

    def scanned(self, library: str) -> float:
        with self._lock:
            return float(self._state(f"scanned:{library}") or 0)
