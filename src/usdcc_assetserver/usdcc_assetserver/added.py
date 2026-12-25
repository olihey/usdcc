"""The libraries added while the server runs, on its page or over the API (docs/done/ASSET_SERVER_WEB.md §5.5).

    libraries.json, in the server's --state:
    {"format": "usdcc-assetserver-libraries", "version": 1, "libraries": ["matlib"]}

Those of `serve --library` aren't in it: they're the command line's, and stay until that changes.
Only the server writes this file.
"""

from __future__ import annotations

import contextlib
import json
import os
import re
from collections.abc import Iterable
from pathlib import Path

from .library import why_not_a_name

FORMAT = "usdcc-assetserver-libraries"

_ORIGIN = re.compile(r"https?://(?:[A-Za-z0-9.-]+|\[[0-9A-Fa-f:.]+\])(?::[0-9]{1,5})?")


def why_not_an_origin(origin: str) -> str:
    """Why `origin` can't be the address of a page, as a sentence; empty when it can."""
    if _ORIGIN.fullmatch(origin):
        return ""
    return f"'{origin}' isn't the address of a page: http:// or https://, a host, and a port if there's one"


class BadAdded(Exception):
    """The file can't be read or written, as a sentence."""


class Added:
    def __init__(self, path: Path | None, *, fixed: Iterable[str] = ()) -> None:
        """`path` is the file; None for a list that goes with the process. `fixed` is the command line's."""
        self.path = path
        self.fixed = frozenset(fixed)
        self._kept: list[str] = []

    def names(self) -> list[str]:
        """The libraries added, without those the command line has too."""
        return [name for name in self._read() if name not in self.fixed]

    def add(self, name: str) -> None:
        names = self._read()
        if name not in names:
            self._write([*names, name])

    def remove(self, name: str) -> None:
        self._write([other for other in self._read() if other != name])

    def _read(self) -> list[str]:
        if self.path is None:
            return list(self._kept)
        try:
            found = json.loads(self.path.read_text(encoding="utf-8"))
            names = found["libraries"]
            if found["format"] != FORMAT or not isinstance(names, list):
                raise ValueError
            if any(not isinstance(name, str) or why_not_a_name(name) for name in names):
                raise ValueError
        except FileNotFoundError:
            return []
        except OSError as failure:
            raise BadAdded(f"The libraries file {self.path} can't be read: {failure.strerror}") from failure
        except (ValueError, KeyError, TypeError) as failure:
            raise BadAdded(f"{self.path} isn't a libraries file of this server's") from failure
        return list(dict.fromkeys(names))

    def _write(self, names: list[str]) -> None:
        if self.path is None:
            self._kept = names
            return
        beside = self.path.with_name(self.path.name + ".new")
        try:
            self.path.parent.mkdir(parents=True, exist_ok=True)
            beside.write_text(
                json.dumps({"format": FORMAT, "version": 1, "libraries": names}, indent=2) + "\n", encoding="utf-8"
            )
            os.replace(beside, self.path)
        except OSError as failure:
            with contextlib.suppress(OSError):
                beside.unlink()
            raise BadAdded(f"The libraries file {self.path} can't be written: {failure.strerror}") from failure
