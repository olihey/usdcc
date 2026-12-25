"""A library: one bucket of the store, laid out like a library folder (docs/in-progress/ASSET_SERVER.md §1).

What a library can be called, which of the store's keys are files of it, and how the index is
kept equal to the store: by the store's events as they come, and by a scan for what no event
told of (§8.1). The labels on files' revisions follow the same way, read from each file's labels
file when that has changed (docs/done/REVISION_LABELS.md §3.4).
"""

from __future__ import annotations

import asyncio
import contextlib
import logging
import re
import time
from collections.abc import Callable, Iterable, Sequence

from .index import File, Index, Scanned
from .labels import Labels, labelled_file, labels_key
from .store import Store, StoreError, StoreEvent

log = logging.getLogger("usdcc_assetserver")

# A library's name is its bucket's, and the name in a path: usdcc://show/Props/Crate.usd.
# What both allow: lowercase letters, digits and '-', 3 to 63 of them, not '-' at either end.
_NAME = re.compile(r"[a-z0-9][a-z0-9-]{1,61}[a-z0-9]")

# usdcc://join/... is an invite link of Peers
# (docs/in-progress/ASSET_SERVER_IMPLEMENTATION.md §3.1).
RESERVED = frozenset({"join"})

# What's remembered of an event, for one that comes again or late: a day.
EVENT_MEMORY_SECONDS = 24 * 3600.0

# Labels files read from the store at once, after a scan.
AT_ONCE = 16


def why_not_a_name(name: str) -> str:
    """Why `name` can't be a library's, as a sentence; empty when it can."""
    if name in RESERVED:
        return f"'{name}' can't be a library's name: usdcc://{name}/… is an invite link of Peers"
    if not _NAME.fullmatch(name):
        return (
            f"'{name}' can't be a library's name: it's 3 to 63 lowercase letters, digits and '-', "
            "and begins and ends with a letter or digit"
        )
    return ""


def is_path(path: str) -> bool:
    """Whether `path` is a file's or folder's in a library: names with one '/' between them.

    The store takes any key. "a//b", "a/", "../a" and a name with a backslash or a control
    character aren't paths a client could ask for and get the same file on every system, so
    such a key is no file of the library.
    """
    if not path or len(path.encode()) > 1024:
        return False
    return all(
        name not in ("", ".", "..") and "\\" not in name and all(ord(character) >= 32 for character in name)
        for name in path.split("/")
    )


def is_hidden(path: str) -> bool:
    """In or under a folder whose name begins with a dot, as `.asset_info` is."""
    return any(name.startswith(".") for name in path.split("/")[:-1])


class NoLibrary(Exception):
    """The store has no bucket for a library, or one that keeps no versions."""


class Libraries:
    """The libraries one server serves, and their index kept equal to the store."""

    def __init__(
        self,
        store: Store,
        index: Index,
        names: Sequence[str],
        *,
        clock: Callable[[], float] = time.time,
        scan_hours: float = 24.0,
    ) -> None:
        self.store = store
        self.index = index
        self.names = tuple(dict.fromkeys(names))
        self._clock = clock
        self._scan_hours = scan_hours
        self._scanning = {name: asyncio.Lock() for name in self.names}
        self._nightly: asyncio.Task[None] | None = None
        self._soon: dict[str, asyncio.Task[None]] = {}

    @property
    def clock(self) -> Callable[[], float]:
        """The libraries' time, in seconds: what a test sets."""
        return self._clock

    async def check(self) -> None:
        """NoLibrary when the store has no bucket for one of them, or one that keeps no versions."""
        for name in self.names:
            try:
                kept = await self.store.keeps_versions(name)
            except StoreError as failure:
                if failure.status == 404:
                    raise NoLibrary(
                        f"The store has no bucket '{name}': `usdcc-assetserver setup --library {name}` makes it"
                    ) from failure
                raise
            if not kept:
                raise NoLibrary(f"The bucket '{name}' keeps no versions: `usdcc-assetserver setup` turns that on")

    def add(self, name: str) -> None:
        """Serves one library more from here on. What's in it is known once it's scanned."""
        if name not in self.names:
            self._scanning.setdefault(name, asyncio.Lock())
            self.names = (*self.names, name)

    def drop(self, name: str) -> None:
        """Serves a library no more. Its bucket and what the index has of it stay."""
        self.names = tuple(other for other in self.names if other != name)
        task = self._soon.pop(name, None)
        if task is not None:
            task.cancel()

    def scan_soon(self, name: str) -> None:
        """Starts a scan and doesn't wait for it. One that's started already is enough."""
        if name in self._soon:
            return

        async def run() -> None:
            try:
                await self.scan(name)
            except StoreError as failure:
                log.warning("The scan of '%s' stopped: %s", name, failure)
            except Exception:
                log.exception("The scan of '%s' broke", name)
            finally:
                if self._soon.get(name) is asyncio.current_task():
                    del self._soon[name]

        self._soon[name] = asyncio.create_task(run())

    def scanning(self, name: str) -> bool:
        return name in self._soon or (name in self._scanning and self._scanning[name].locked())

    async def scanned(self, name: str) -> None:
        """Waits for the scan that scan_soon() started, if one is running."""
        task = self._soon.get(name)
        if task is not None:
            await asyncio.wait([task])

    async def start(self) -> None:
        """Scans the libraries the index knows nothing of yet, and from then on now and then."""
        for name in self.names:
            if not await asyncio.to_thread(self.index.scanned, name):
                await self.scan(name)
        if self._scan_hours > 0:
            self._nightly = asyncio.create_task(self._scan_now_and_then())

    async def stop(self) -> None:
        if self._nightly is not None:
            self._nightly.cancel()
            with contextlib.suppress(asyncio.CancelledError):
                await self._nightly
            self._nightly = None
        soon = list(self._soon.values())
        for task in soon:
            task.cancel()
        for task in soon:
            with contextlib.suppress(asyncio.CancelledError):
                await task

    async def scan(self, name: str) -> Scanned:
        """Pages through the library's bucket and makes the index equal to it."""
        async with self._scanning[name]:
            scan = await asyncio.to_thread(self.index.begin_scan, name, self._clock())
            files = added = changed = 0
            after = ""
            while True:
                page = await self.store.list_keys(name, after=after)
                rows = [
                    File(name, found.key, found.size, found.modified, found.etag)
                    for found in page.objects
                    if is_path(found.key)
                ]
                new, other = await asyncio.to_thread(self.index.scan_page, name, scan, rows)
                files, added, changed = files + len(rows), added + new, changed + other
                if not page.next:
                    break
                after = page.next
            removed = await asyncio.to_thread(self.index.end_scan, name, scan, self._clock())
            await self._follow_labels(name)
        found = Scanned(files, added, changed, removed)
        log.info("Scanned '%s': %d files, %d new, %d changed, %d gone", name, files, added, changed, removed)
        return found

    async def apply(self, events: Iterable[StoreEvent]) -> int:
        """The store's events into the index. Answers how many were news.

        An event of another bucket, or of a key that's no path, is nothing to a library. One
        that came before, or that's older than what's known of its file, isn't applied again.
        """
        applied = 0
        for event in events:
            if event.bucket not in self.names or not is_path(event.key):
                continue
            now = self._clock()
            if event.kind == "put" and event.etag:
                file = File(
                    event.bucket, event.key, event.size, event.time or now, event.etag, event.version, event.sha256
                )
                news = await asyncio.to_thread(self.index.put, file, sequencer=event.sequencer, now=now)
            else:
                # A delete is a marker over the file, or one version of it gone: then an older
                # one may be the newest again. The event doesn't say which, the store does.
                news = await self._as_the_store_has_it(event.bucket, event.key, event.sequencer, now)
            applied += news
            file = labelled_file(event.key)
            if file is not None:
                await self._read_labels(event.bucket, file)
        return applied

    async def _follow_labels(self, name: str) -> None:
        """The labels of every file whose labels file is another than the index read, or gone."""
        limit = asyncio.Semaphore(AT_ONCE)

        async def one(file: str, etag: str) -> None:
            async with limit:
                if etag:
                    await self._read_labels(name, file)
                else:
                    await asyncio.to_thread(self.index.set_labels, name, file, "", {})

        await asyncio.gather(
            *(one(file, etag) for file, etag in await asyncio.to_thread(self.index.stale_labels, name))
        )

    async def _read_labels(self, name: str, file: str) -> None:
        """The file's labels into the index, as the store has them now."""
        found = await self.store.get_small(name, labels_key(file))
        if found is None:
            await asyncio.to_thread(self.index.set_labels, name, file, "", {})
            return
        data, stored = found
        try:
            labels = Labels.of_json(data, stored.etag).revisions()
        except ValueError:
            # Not a labels file: nothing has a label by it, and it isn't read again until it changes.
            labels = {}
        await asyncio.to_thread(self.index.set_labels, name, file, stored.etag, labels)

    async def _as_the_store_has_it(self, name: str, path: str, sequencer: str, now: float) -> bool:
        found = await self.store.head(name, path)
        if found is None:
            return await asyncio.to_thread(self.index.remove, name, path, sequencer=sequencer, now=now)
        file = File(name, path, found.size, found.modified, found.etag, found.version, found.sha256)
        return await asyncio.to_thread(self.index.put, file, sequencer=sequencer, now=now)

    async def _scan_now_and_then(self) -> None:
        # For what a full queue of the store's dropped: the only repair there is.
        while True:
            await asyncio.sleep(self._scan_hours * 3600)
            for name in self.names:
                try:
                    await self.scan(name)
                except StoreError as failure:
                    log.warning("The scan of '%s' stopped: %s", name, failure)
            await asyncio.to_thread(self.index.forget_events, self._clock() - EVENT_MEMORY_SECONDS)
