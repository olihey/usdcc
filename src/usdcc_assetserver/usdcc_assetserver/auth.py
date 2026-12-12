"""Logins: a file of users, their tokens, and what each may do in each library
(docs/ASSET_SERVER.md §12).

    users.json, in the server's --state:
    {"format": "usdcc-assetserver-users", "version": 1,
     "users": {"anna": {"tokens": [{"sha256": "…", "made": "2026-12-11T10:15:00Z"}],
                        "libraries": {"show": ["read", "write"]}}}}

A token is 32 random bytes, shown once when it's made. The file has its SHA-256 only, which is
enough for a token nobody can guess, so the file being read doesn't give anyone a login.

The server reads the file again when it has changed: `usdcc-assetserver users add` needs no
restart.
"""

from __future__ import annotations

import contextlib
import hashlib
import json
import os
import re
import secrets
import threading
from collections.abc import Iterable, Mapping
from dataclasses import dataclass, field
from datetime import UTC, datetime
from pathlib import Path

FORMAT = "usdcc-assetserver-users"

# What a user may do in a library. "admin" is all of them.
RIGHTS = ("read", "write", "meta", "labels", "admin")

# Every library the server has.
EVERY = "*"

# What a token begins with, so one is known when seen. Not a secret.
TOKEN_PREFIX = "uas_"  # noqa: S105

# A user's name goes into the store's metadata and into every event.
_USER = re.compile(r"[A-Za-z0-9][A-Za-z0-9._@-]{0,63}")


class BadUsers(Exception):
    """The users file can't be read or written, or a change to it can't be, as a sentence."""


@dataclass(frozen=True)
class User:
    name: str
    libraries: Mapping[str, frozenset[str]] = field(default_factory=dict)
    tokens: int = 0

    def rights(self, library: str) -> frozenset[str]:
        held = self.libraries.get(library, frozenset()) | self.libraries.get(EVERY, frozenset())
        return frozenset(RIGHTS) if "admin" in held else held

    def may(self, library: str, right: str) -> bool:
        return right in self.rights(library)


def digest(token: str) -> str:
    return hashlib.sha256(token.encode()).hexdigest()


class Users:
    def __init__(self, path: str | Path) -> None:
        self.path = Path(path)
        self._lock = threading.Lock()
        self._read_at: tuple[int, int] | None = None
        self._users: dict[str, User] = {}
        self._by_token: dict[str, str] = {}

    def find(self, token: str) -> User | None:
        """Whose token this is."""
        with self._lock:
            self._refresh()
            name = self._by_token.get(digest(token))
            return self._users.get(name) if name else None

    def all(self) -> list[User]:
        with self._lock:
            self._refresh()
            return sorted(self._users.values(), key=lambda user: user.name)

    def add(self, name: str, library: str = "", rights: Iterable[str] = ()) -> str:
        """A new token for the user, who is made if new, and answered once.

        With `library`, what they may do there is set to `rights`.
        """
        if not _USER.fullmatch(name):
            raise BadUsers(
                f"'{name}' can't be a user's name: it's up to 64 letters, digits and . _ @ -, "
                "and begins with a letter or digit"
            )
        wanted = sorted(set(rights))
        unknown = [right for right in wanted if right not in RIGHTS]
        if unknown:
            raise BadUsers(f"'{unknown[0]}' isn't something a user may do: {', '.join(RIGHTS)}")
        if wanted and not library:
            raise BadUsers("What a user may do is said for a library: --library <name>, or --library '*' for all")
        token = TOKEN_PREFIX + secrets.token_urlsafe(32)
        with self._lock:
            users = self._load()
            user = users.setdefault(name, {"tokens": [], "libraries": {}})
            made = datetime.now(UTC).isoformat(timespec="seconds").replace("+00:00", "Z")
            user["tokens"].append({"sha256": digest(token), "made": made})
            if library:
                user["libraries"][library] = wanted
            self._save(users)
        return token

    def remove(self, name: str) -> bool:
        """The user and every token of theirs. False when there's no such user."""
        with self._lock:
            users = self._load()
            if name not in users:
                return False
            del users[name]
            self._save(users)
        return True

    def _refresh(self) -> None:
        try:
            found = self.path.stat()
            stamp: tuple[int, int] | None = (found.st_mtime_ns, found.st_size)
        except OSError:
            stamp = None
        if stamp == self._read_at and (stamp is not None or not self._users):
            return
        users = self._load()
        self._users = {
            name: User(
                name,
                {library: frozenset(rights) for library, rights in entry["libraries"].items()},
                len(entry["tokens"]),
            )
            for name, entry in users.items()
        }
        self._by_token = {token["sha256"]: name for name, entry in users.items() for token in entry["tokens"]}
        self._read_at = stamp

    def _load(self) -> dict[str, dict]:
        try:
            text = self.path.read_text(encoding="utf-8")
        except FileNotFoundError:
            return {}
        except OSError as failure:
            raise BadUsers(f"The users file {self.path} can't be read: {failure.strerror}") from failure
        try:
            found = json.loads(text)
            if found.get("format") != FORMAT or not isinstance(found.get("users"), dict):
                raise ValueError
            users: dict[str, dict] = {}
            for name, entry in found["users"].items():
                tokens = [
                    {"sha256": str(token["sha256"]), "made": str(token.get("made", ""))} for token in entry["tokens"]
                ]
                libraries = {
                    str(library): sorted(str(right) for right in rights)
                    for library, rights in entry["libraries"].items()
                }
                users[str(name)] = {"tokens": tokens, "libraries": libraries}
        except (ValueError, KeyError, TypeError, AttributeError) as failure:
            raise BadUsers(f"{self.path} isn't a users file of this server's") from failure
        return users

    def _save(self, users: dict[str, dict]) -> None:
        text = json.dumps({"format": FORMAT, "version": 1, "users": users}, indent=2, sort_keys=True) + "\n"
        beside = self.path.with_name(self.path.name + ".new")
        try:
            self.path.parent.mkdir(parents=True, exist_ok=True)
            # Made for its owner alone before anything is in it. Windows has no such bits.
            with os.fdopen(
                os.open(beside, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w", encoding="utf-8"
            ) as file:
                file.write(text)
            os.replace(beside, self.path)
        except OSError as failure:
            with contextlib.suppress(OSError):
                beside.unlink()
            raise BadUsers(f"The users file {self.path} can't be written: {failure.strerror}") from failure
