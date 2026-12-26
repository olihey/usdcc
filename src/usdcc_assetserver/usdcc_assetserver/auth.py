"""Logins: a file of users, their tokens, and what each may do in each library
(docs/in-progress/ASSET_SERVER.md §12).

    users.json, in the server's --state:
    {"format": "usdcc-assetserver-users", "version": 1,
     "users": {"anna": {"tokens": [{"sha256": "…", "made": "2026-12-11T10:15:00Z", "note": "laptop"}],
                        "libraries": {"show": ["read", "write"]}}}}

A token is 32 random bytes, shown once when it's made. The file has its SHA-256 only, which is
enough for a token nobody can guess, so the file being read doesn't give anyone a login.

The server reads the file again when it has changed: `usdcc-assetserver users add` needs no
restart. The command and the server both write it, each the whole file: one at a time, by a lock
on a file beside it.
"""

from __future__ import annotations

import contextlib
import hashlib
import json
import os
import re
import secrets
import threading
from collections.abc import Iterable, Iterator, Mapping
from dataclasses import dataclass, field
from datetime import UTC, datetime
from pathlib import Path

if os.name == "nt":
    import msvcrt
else:
    import fcntl

FORMAT = "usdcc-assetserver-users"

# What a user may do in a library. "admin" is all of them.
RIGHTS = ("read", "write", "meta", "labels", "admin")

# Every library the server has.
EVERY = "*"

# What a token begins with, so one is known when seen. Not a secret.
TOKEN_PREFIX = "uas_"  # noqa: S105

# The most a token's note can be.
NOTE_LENGTH = 200

# A user's name goes into the store's metadata and into every event.
_USER = re.compile(r"[A-Za-z0-9][A-Za-z0-9._@-]{0,63}")


class BadUsers(Exception):
    """The users file can't be read or written, or a change to it can't be, as a sentence.

    `status` and `code` are what the API answers it with: 500 is the file itself.
    """

    def __init__(self, message: str, status: int = 500, code: str = "users_file") -> None:
        super().__init__(message)
        self.status = status
        self.code = code


@dataclass(frozen=True)
class Token:
    """A token as it can be shown: never itself, and not its whole hash."""

    id: str
    made: str
    note: str = ""


@dataclass(frozen=True)
class User:
    name: str
    libraries: Mapping[str, frozenset[str]] = field(default_factory=dict)
    tokens: int = 0
    held: tuple[Token, ...] = ()

    @property
    def runs_the_server(self) -> bool:
        """Whether they may manage its users and its libraries: `admin` in every library."""
        return "admin" in self.libraries.get(EVERY, frozenset())

    def rights(self, library: str) -> frozenset[str]:
        held = self.libraries.get(library, frozenset()) | self.libraries.get(EVERY, frozenset())
        return frozenset(RIGHTS) if "admin" in held else held

    def may(self, library: str, right: str) -> bool:
        return right in self.rights(library)


def digest(token: str) -> str:
    return hashlib.sha256(token.encode()).hexdigest()


def token_id(sha256: str) -> str:
    """What a token is called where it's listed: enough of its hash to tell it from another."""
    return sha256[:12]


def _checked_rights(rights: Iterable[str]) -> list[str]:
    wanted = sorted(set(rights))
    unknown = [right for right in wanted if right not in RIGHTS]
    if unknown:
        raise BadUsers(f"'{unknown[0]}' isn't something a user may do: {', '.join(RIGHTS)}", 400, "bad_request")
    return wanted


def _new_token(note: str = "") -> tuple[str, dict[str, str]]:
    """A token, and what's kept of it."""
    token = TOKEN_PREFIX + secrets.token_urlsafe(32)
    made = datetime.now(UTC).isoformat(timespec="seconds").replace("+00:00", "Z")
    kept = {"sha256": digest(token), "made": made}
    if note.strip():
        kept["note"] = note.strip()[:NOTE_LENGTH]
    return token, kept


def _run_by_somebody(users: Mapping[str, dict]) -> bool:
    return any(entry["tokens"] and "admin" in entry["libraries"].get(EVERY, ()) for entry in users.values())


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
        self._check_name(name)
        wanted = _checked_rights(rights)
        if wanted and not library:
            raise BadUsers("What a user may do is said for a library: --library <name>, or --library '*' for all")
        token, kept = _new_token()
        with self._changing() as users:
            user = users.setdefault(name, {"tokens": [], "libraries": {}})
            user["tokens"].append(kept)
            if library:
                user["libraries"][library] = wanted
        return token

    def remove(self, name: str) -> bool:
        """The user and every token of theirs. False when there's no such user."""
        with self._changing() as users:
            return users.pop(name, None) is not None

    # What the API does. Each leaves somebody who runs the server, if there was one.

    def create(self, name: str, libraries: Mapping[str, Iterable[str]], note: str = "") -> str:
        """A user who isn't there yet, with their rights. Answers their first token, once."""
        self._check_name(name)
        wanted = {library: _checked_rights(rights) for library, rights in libraries.items()}
        token, kept = _new_token(note)
        with self._changing() as users:
            if name in users:
                raise BadUsers(f"There's a user '{name}' already", 409, "exists")
            users[name] = {"tokens": [kept], "libraries": {library: held for library, held in wanted.items() if held}}
        return token

    def set_rights(self, name: str, libraries: Mapping[str, Iterable[str]]) -> None:
        """What the user may do, in every library: those not named, nothing."""
        wanted = {library: _checked_rights(rights) for library, rights in libraries.items()}
        with self._changing(keep_one=True) as users:
            self._of(users, name)["libraries"] = {library: held for library, held in wanted.items() if held}

    def add_token(self, name: str, note: str = "") -> str:
        """One token more for the user, answered once."""
        token, kept = _new_token(note)
        with self._changing() as users:
            self._of(users, name)["tokens"].append(kept)
        return token

    def remove_token(self, name: str, token: str) -> None:
        """Takes back the token listed as `token`."""
        with self._changing(keep_one=True) as users:
            user = self._of(users, name)
            left = [kept for kept in user["tokens"] if token_id(kept["sha256"]) != token]
            if len(left) == len(user["tokens"]):
                raise BadUsers(f"'{name}' has no token '{token}'", 404, "not_found")
            user["tokens"] = left

    def remove_user(self, name: str) -> None:
        with self._changing(keep_one=True) as users:
            self._of(users, name)
            del users[name]

    @staticmethod
    def _check_name(name: str) -> None:
        if not _USER.fullmatch(name):
            raise BadUsers(
                f"'{name}' can't be a user's name: it's up to 64 letters, digits and . _ @ -, "
                "and begins with a letter or digit",
                400,
                "bad_request",
            )

    @staticmethod
    def _of(users: dict[str, dict], name: str) -> dict:
        if name not in users:
            raise BadUsers(f"There's no user '{name}'", 404, "not_found")
        return users[name]

    @contextlib.contextmanager
    def _changing(self, *, keep_one: bool = False) -> Iterator[dict[str, dict]]:
        """The users to change, written when the block ends, if it changed them.

        With `keep_one`, a change that leaves nobody who runs the server is refused.
        """
        with self._lock, self._alone():
            users = self._load()
            before, run = json.dumps(users, sort_keys=True), _run_by_somebody(users)
            yield users
            if keep_one and run and not _run_by_somebody(users):
                raise BadUsers(
                    "That would leave nobody who runs this server: give somebody else `admin` in every library first",
                    409,
                    "last_admin",
                )
            if json.dumps(users, sort_keys=True) != before:
                self._save(users)

    @contextlib.contextmanager
    def _alone(self) -> Iterator[None]:
        """The only program that changes the file. The system lets go of the lock if this one dies."""
        beside = self.path.with_name(self.path.name + ".lock")
        try:
            self.path.parent.mkdir(parents=True, exist_ok=True)
            held = os.open(beside, os.O_RDWR | os.O_CREAT, 0o600)
        except OSError as failure:
            raise BadUsers(f"The users file {self.path} can't be written: {failure.strerror}") from failure
        try:
            if os.name == "nt":
                # Tries for ten seconds, and then it's an OSError.
                msvcrt.locking(held, msvcrt.LK_LOCK, 1)
            else:
                fcntl.flock(held, fcntl.LOCK_EX)
            yield
        finally:
            if os.name == "nt":
                with contextlib.suppress(OSError):
                    os.lseek(held, 0, os.SEEK_SET)
                    msvcrt.locking(held, msvcrt.LK_UNLCK, 1)
            os.close(held)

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
                tuple(Token(token_id(kept["sha256"]), kept["made"], kept.get("note", "")) for kept in entry["tokens"]),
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
                tokens = []
                for token in entry["tokens"]:
                    kept = {"sha256": str(token["sha256"]), "made": str(token.get("made", ""))}
                    if token.get("note"):
                        kept["note"] = str(token["note"])
                    tokens.append(kept)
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
