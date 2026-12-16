"""Removes: files and whole folders taken out of a library (docs/ASSET_SERVER_WEB.md §5.3).

S3 removes one key at a time, so a folder is a job that's answered at once and asked about
while it runs, as a move is. The store leaves a marker over each file and keeps its versions.

The revisions of the files are left where they are: a stage pinned to one goes on reading.
Nothing is taken back when the store refuses a file. The others are gone, and that one is named.
"""

from __future__ import annotations

import asyncio
import contextlib
import logging
import secrets
import time
from collections.abc import Callable, Sequence
from dataclasses import dataclass, field

from .labels import REVISIONS_FOLDER
from .moves import DONE, FAILED, FAILED_NAMED, KEPT, KEPT_SECONDS, RUNNING, each, keys_under, why
from .store import Store, StoreError

log = logging.getLogger("usdcc_assetserver")


@dataclass
class Remove:
    id: str
    library: str
    files: tuple[str, ...]
    folders: tuple[str, ...]
    by: str
    state: str = RUNNING
    count: int = 0  # how many files there are to remove, once they're counted
    removed: int = 0
    failed: list[tuple[str, str]] = field(default_factory=list)  # paths still there, each with why
    ended: float = 0.0

    def touches(self, path: str) -> bool:
        """Whether `path` is in, under or above what this removes."""
        return any(
            path == mine or path.startswith(mine + "/") or mine.startswith(path + "/")
            for mine in (*self.files, *self.folders)
        )


class Removes:
    def __init__(self, store: Store, *, clock: Callable[[], float] = time.time) -> None:
        self._store = store
        self._clock = clock
        self._removes: dict[str, Remove] = {}
        self._tasks: dict[str, asyncio.Task[None]] = {}

    def get(self, remove: str) -> Remove | None:
        return self._removes.get(remove)

    def busy(self, library: str, *paths: str) -> Remove | None:
        """A remove still running that touches one of `paths`."""
        for remove in self._removes.values():
            if remove.state == RUNNING and remove.library == library and any(remove.touches(path) for path in paths):
                return remove
        return None

    def start(self, library: str, files: Sequence[str], folders: Sequence[str], *, by: str) -> Remove:
        """Starts removing and answers at once."""
        self._forget()
        remove = Remove(secrets.token_urlsafe(9), library, tuple(files), tuple(folders), by)
        self._removes[remove.id] = remove
        self._tasks[remove.id] = asyncio.create_task(self._run(remove))
        return remove

    async def wait(self, remove: Remove) -> Remove:
        task = self._tasks.get(remove.id)
        if task is not None:
            await task
        return remove

    async def stop(self) -> None:
        """Stops what's running. What was removed by then stays so."""
        tasks = list(self._tasks.values())
        for task in tasks:
            task.cancel()
        for task in tasks:
            with contextlib.suppress(asyncio.CancelledError):
                await task

    def _forget(self) -> None:
        ended = sorted(
            (remove for remove in self._removes.values() if remove.state != RUNNING), key=lambda remove: remove.ended
        )
        too_old, over = self._clock() - KEPT_SECONDS, max(0, len(ended) - KEPT)
        for at, remove in enumerate(ended):
            if at < over or remove.ended < too_old:
                del self._removes[remove.id]

    async def _run(self, remove: Remove) -> None:
        named = (*remove.files, *remove.folders)[0]
        state = FAILED
        try:
            keys = set(remove.files)
            for folder in remove.folders:
                keys.update(
                    key for key in await keys_under(self._store, remove.library, folder + "/") if not _is_revision(key)
                )
            remove.count = len(keys)

            async def one(key: str) -> None:
                await self._store.delete(remove.library, key)
                remove.removed += 1

            refused = await each(sorted(keys), one)
            remove.failed = refused[:FAILED_NAMED]
            state = FAILED if refused else DONE
            log.info("'%s' removed %d files of '%s'", remove.by, remove.removed, remove.library)
        except asyncio.CancelledError:
            remove.failed.append((named, "the server was stopped before it was through"))
            raise
        except StoreError as failure:
            log.warning("Removing '%s' from '%s' stopped: %s", named, remove.library, failure)
            remove.failed.append((named, why(failure)))
        except Exception:
            log.exception("Removing '%s' from '%s' broke", named, remove.library)
            remove.failed.append((named, "the server couldn't do it; its log says why"))
        finally:
            remove.ended = self._clock()
            remove.state = state
            self._tasks.pop(remove.id, None)


def _is_revision(key: str) -> bool:
    return f"/{REVISIONS_FOLDER}/" in "/" + key
