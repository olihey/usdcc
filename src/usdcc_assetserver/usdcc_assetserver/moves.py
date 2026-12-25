"""Moves: a file or a folder under another path of its library (docs/in-progress/ASSET_SERVER.md §5.2).

S3 has no rename. A move is a copy inside the store and then a delete, file by file, started
by the server; no file's bytes pass through it. A folder of 100,000 files is 100,000 of each,
so a folder's move is a job that's answered at once and asked about while it runs.

Every file is copied before any is deleted. A copy that fails stops the move with the source
as it was and the copies taken back, so nothing is ever in neither place. A delete that fails
leaves that file in both.

A file's move takes the folder of its revisions along (docs/done/FILE_REVISIONS.md §3.4): the keys
under one prefix go to another, as part of the same move.

The index hears of each copy and delete from the store, as of any other change. Jobs are kept
in memory: a server stopped in the middle leaves the files it had copied in both places.
"""

from __future__ import annotations

import asyncio
import contextlib
import logging
import secrets
import time
from collections.abc import Awaitable, Callable
from dataclasses import dataclass, field

from .store import Store, StoreError

log = logging.getLogger("usdcc_assetserver")

RUNNING = "running"
DONE = "done"
FAILED = "failed"

# Requests to the store at once, for one move.
AT_ONCE = 8
# Finished moves that can still be asked about, and for how long.
KEPT = 1000
KEPT_SECONDS = 3600.0
# The most paths a failed move names.
FAILED_NAMED = 100


@dataclass
class Move:
    id: str
    library: str
    source: str
    target: str
    by: str
    folder: bool
    # Keys that go with a file: those under the first prefix go under the second.
    beside: tuple[str, str] = ("", "")
    state: str = RUNNING
    files: int = 0  # how many there are to move, once they're counted
    copied: int = 0
    removed: int = 0
    # Paths that aren't moved, each with why. For a failed copy the source is as it was.
    failed: list[tuple[str, str]] = field(default_factory=list)
    started: float = 0.0
    ended: float = 0.0

    def touches(self, path: str) -> bool:
        """Whether `path` is in, under or above what this move reads or writes."""
        return any(
            path == mine or path.startswith(mine + "/") or mine.startswith(path + "/")
            for mine in (self.source, self.target)
        )


class Moves:
    def __init__(self, store: Store, *, clock: Callable[[], float] = time.time) -> None:
        self._store = store
        self._clock = clock
        self._moves: dict[str, Move] = {}
        self._tasks: dict[str, asyncio.Task[None]] = {}

    def get(self, move: str) -> Move | None:
        return self._moves.get(move)

    def busy(self, library: str, *paths: str) -> Move | None:
        """A move still running that reads or writes one of `paths`."""
        for move in self._moves.values():
            if move.state == RUNNING and move.library == library and any(move.touches(path) for path in paths):
                return move
        return None

    def start(
        self, library: str, source: str, target: str, *, by: str, folder: bool, beside: tuple[str, str] = ("", "")
    ) -> Move:
        """Starts the move and answers it at once. wait() is for who wants its end."""
        self._forget()
        move = Move(secrets.token_urlsafe(9), library, source, target, by, folder, beside=beside, started=self._clock())
        self._moves[move.id] = move
        self._tasks[move.id] = asyncio.create_task(self._run(move))
        return move

    async def wait(self, move: Move) -> Move:
        task = self._tasks.get(move.id)
        if task is not None:
            await task
        return move

    async def stop(self) -> None:
        """Stops what's running. What a move had copied by then stays in both places."""
        tasks = list(self._tasks.values())
        for task in tasks:
            task.cancel()
        for task in tasks:
            with contextlib.suppress(asyncio.CancelledError):
                await task

    def _forget(self) -> None:
        ended = [move for move in self._moves.values() if move.state != RUNNING]
        too_old = self._clock() - KEPT_SECONDS
        ended.sort(key=lambda move: move.ended)
        over = max(0, len(ended) - KEPT)
        for at, move in enumerate(ended):
            if at < over or move.ended < too_old:
                del self._moves[move.id]

    async def _run(self, move: Move) -> None:
        try:
            await self._move(move)
        except asyncio.CancelledError:
            move.state = FAILED
            self._failed(move, move.source, "the server was stopped before the move was through")
            raise
        except StoreError as failure:
            log.warning("The move of '%s' in '%s' stopped: %s", move.source, move.library, failure)
            move.state = FAILED
            self._failed(move, move.source, why(failure))
        except Exception:
            log.exception("The move of '%s' in '%s' broke", move.source, move.library)
            move.state = FAILED
            self._failed(move, move.source, "the server couldn't do it; its log says why")
        finally:
            move.ended = self._clock()
            self._tasks.pop(move.id, None)

    @staticmethod
    def _failed(move: Move, path: str, why: str) -> None:
        if len(move.failed) < FAILED_NAMED:
            move.failed.append((path, why))

    async def _move(self, move: Move) -> None:
        keys = await self._keys(move)
        move.files = len(keys)
        inside = len(move.source)
        beside_from, beside_to = move.beside

        def target_of(key: str) -> str:
            if beside_from and key.startswith(beside_from):
                return beside_to + key[len(beside_from) :]
            return move.target + key[inside:]

        copied: list[str] = []

        async def copy(key: str) -> None:
            await self._store.copy(move.library, key, target_of(key))
            copied.append(key)
            move.copied += 1

        refused = await each(keys, copy)
        if refused:
            # Back to how it was: the source untouched, the target without what got there.
            for key, why in refused:
                self._failed(move, key, why)

            async def take_back(key: str) -> None:
                await self._store.delete(move.library, target_of(key))

            await each(copied, take_back)
            move.copied = 0
            move.state = FAILED
            return

        async def remove(key: str) -> None:
            await self._store.delete(move.library, key)
            move.removed += 1

        for key, why in await each(keys, remove):
            self._failed(move, key, f"it's at '{target_of(key)}' too: {why}")
        move.state = FAILED if move.failed else DONE

    async def _keys(self, move: Move) -> list[str]:
        keys = [move.source] if not move.folder else await keys_under(self._store, move.library, move.source + "/")
        if move.beside[0]:
            keys += await keys_under(self._store, move.library, move.beside[0])
        return keys


async def keys_under(store: Store, library: str, prefix: str) -> list[str]:
    """Every key of the library that begins with `prefix`, as the store has them."""
    keys: list[str] = []
    after = ""
    while True:
        page = await store.list_keys(library, prefix=prefix, after=after)
        keys += [found.key for found in page.objects]
        if not page.next:
            return keys
        after = page.next


async def each(keys: list[str], call: Callable[[str], Awaitable[None]]) -> list[tuple[str, str]]:
    """Calls `call` for every key, some at once. Answers the keys the store refused, with why."""
    refused: list[tuple[str, str]] = []
    waiting = iter(keys)

    async def worker() -> None:
        for key in waiting:
            try:
                await call(key)
            except StoreError as failure:
                log.warning("The store, about '%s': %s", key, failure)
                refused.append((key, why(failure)))

    await asyncio.gather(*(worker() for _ in range(min(AT_ONCE, len(keys)))))
    return refused


def why(failure: StoreError) -> str:
    """Why the store didn't do something, for the user."""
    # Not the store's own words, which may name what's its own: they're in the log.
    return "the store didn't answer" if failure.status == 0 else f"the store refused it ({failure.code})"
