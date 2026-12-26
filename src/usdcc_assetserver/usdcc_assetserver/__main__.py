"""The asset server's command (docs/in-progress/ASSET_SERVER.md §4).

    usdcc-assetserver setup --store http://127.0.0.1:9000 --library show
                            [--store-keys keys.json] [--events <the store's name for its webhook>]
                            [--origin <the server's address in a browser>]
    usdcc-assetserver users add anna --state /var/lib/assetserver --library show --may read
    usdcc-assetserver serve --store http://127.0.0.1:9000 --library show --state /var/lib/assetserver
                            [--port 8443] [--store-public-url https://store.studio.local]
                            [--events-token-file token.txt] [--certfile cert.pem --keyfile key.pem]
    usdcc-assetserver scan  --store http://127.0.0.1:9000 --library show --state /var/lib/assetserver
    usdcc-assetserver labels add review --store http://127.0.0.1:9000 --library show
                            --state /var/lib/assetserver [--unique] [--needs write] [--color amber]

`setup` makes a library: its bucket in the store, with its versions kept and, with --events, its
changes reported. `users` keeps the logins. `serve` is the server. `scan` makes the server's
index equal to the store now, which the server also does by itself every night. `labels` keeps
the list of the labels a library has for its revisions (docs/done/REVISION_LABELS.md §3.1).

The store's keys are read from --store-keys, a JSON file with "access_key" and "secret_key" that
only the server's user can read, or from USDCC_ASSETSERVER_STORE_ACCESS_KEY and
USDCC_ASSETSERVER_STORE_SECRET_KEY. The token the store sends with its events is read from
--events-token-file or USDCC_ASSETSERVER_EVENTS_TOKEN. Neither is ever an argument: a command
line shows in a process list.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import logging
import os
import stat
import sys
from collections.abc import Callable, Sequence
from pathlib import Path

import httpx

from . import __version__
from .added import Added, BadAdded, why_not_an_origin
from .auth import RIGHTS, BadUsers, Users
from .labels import COLORS, NEEDS, Kind, LabelList, LabelLists, LabelRefused
from .library import Libraries, NoLibrary, why_not_a_name
from .sigv4 import Keys
from .store import Store, StoreError

ACCESS_KEY_VARIABLE = "USDCC_ASSETSERVER_STORE_ACCESS_KEY"
# Variables' names, not secrets.
SECRET_KEY_VARIABLE = "USDCC_ASSETSERVER_STORE_SECRET_KEY"  # noqa: S105
EVENTS_TOKEN_VARIABLE = "USDCC_ASSETSERVER_EVENTS_TOKEN"  # noqa: S105

INDEX_FILE = "index.sqlite"
USERS_FILE = "users.json"
LIBRARIES_FILE = "libraries.json"


class Refused(Exception):
    """Something the command can't go on with, as a sentence for whoever ran it."""


def read_keys(path: str, region: str) -> Keys:
    """The store's keys, from the file or else the environment."""
    if path:
        file = Path(path)
        try:
            found = json.loads(file.read_text(encoding="utf-8"))
        except OSError as failure:
            raise Refused(f"The store's keys can't be read from {path}: {failure.strerror}") from failure
        except ValueError as failure:
            raise Refused(f'{path} isn\'t JSON: it\'s an object with "access_key" and "secret_key"') from failure
        access = found.get("access_key") if isinstance(found, dict) else None
        secret = found.get("secret_key") if isinstance(found, dict) else None
        if not isinstance(access, str) or not isinstance(secret, str) or not access or not secret:
            raise Refused(f'{path} has no "access_key" and "secret_key"')
        # Windows has no such bits: there the file's own permissions say who reads it.
        if os.name == "posix" and file.stat().st_mode & (stat.S_IRWXG | stat.S_IRWXO):
            print(f"Warning: {path} can be read by other users of this machine (chmod 600 {path})", file=sys.stderr)
        return Keys(access, secret, region)
    access = os.environ.get(ACCESS_KEY_VARIABLE, "")
    secret = os.environ.get(SECRET_KEY_VARIABLE, "")
    if not access or not secret:
        raise Refused(
            f"The store's keys aren't given: --store-keys <file>, or {ACCESS_KEY_VARIABLE} and {SECRET_KEY_VARIABLE}"
        )
    return Keys(access, secret, region)


async def setup(store: Store, library: str, events: str, origin: str = "") -> str:
    """Makes the library, and says what's there now."""
    try:
        await store.make_library(library, events=events)
        if origin:
            await store.allow_uploads(library, origin)
        versions = await store.keeps_versions(library)
        # Asked of the store, not taken from --events: a library made before keeps what it had.
        reports = await store.reports_to(library)
    except StoreError as failure:
        # A store that didn't answer has said so in full already.
        raise Refused(failure.message if failure.status == 0 else f"The store refused: {failure}") from failure
    if not versions:
        raise Refused(f"The store made the bucket '{library}' but doesn't keep its versions: it can't hold a library")
    if events and not reports:
        raise Refused(f"The store took --events {events} for the bucket '{library}' but reports nothing of it")
    reported = f"its changes reported to {reports}"
    if not reports:
        reported = "its changes not reported (no --events): only a scan sees them"
    from_page = f" The server's page may upload to it from {origin}." if origin else ""
    return f"The library '{library}' is there: a bucket with its versions kept, and {reported}.{from_page}"


def read_events_token(path: str) -> str:
    """The token the store sends with its events; empty when none is set."""
    if not path:
        return os.environ.get(EVENTS_TOKEN_VARIABLE, "").strip()
    try:
        token = Path(path).read_text(encoding="utf-8").strip()
    except OSError as failure:
        raise Refused(f"The store's token can't be read from {path}: {failure.strerror}") from failure
    if not token:
        raise Refused(f"{path} is empty: it holds the token the store sends with its events")
    return token


def _libraries(arguments: argparse.Namespace) -> list[str]:
    names = list(dict.fromkeys(arguments.library or ()))
    for name in names:
        refusal = why_not_a_name(name)
        if refusal:
            raise Refused(refusal)
    return names


def _state(arguments: argparse.Namespace) -> Path:
    state = Path(arguments.state)
    try:
        state.mkdir(parents=True, exist_ok=True)
    except OSError as failure:
        raise Refused(f"The folder {state} can't be made: {failure.strerror}") from failure
    return state


def _store(arguments: argparse.Namespace, client: httpx.AsyncClient | None, public_url: str = "") -> Store:
    keys = read_keys(arguments.store_keys, arguments.region)
    try:
        return Store(arguments.store, keys, public_url=public_url, client=client)
    except ValueError as failure:
        raise Refused(str(failure)) from failure


async def _checked(libraries: Libraries) -> None:
    try:
        await libraries.check()
    except NoLibrary as failure:
        raise Refused(str(failure)) from failure
    except StoreError as failure:
        raise Refused(failure.message if failure.status == 0 else f"The store refused: {failure}") from failure


async def scan(arguments: argparse.Namespace, client: httpx.AsyncClient | None = None) -> str:
    """Makes the index equal to the store, and says what was different."""
    from .index.sqlite import SqliteIndex

    names, state = _libraries(arguments), _state(arguments)
    store = _store(arguments, client)
    index = SqliteIndex(state / INDEX_FILE)
    try:
        libraries = Libraries(store, index, names, scan_hours=0)
        await _checked(libraries)
        said = []
        for name in names:
            try:
                found = await libraries.scan(name)
            except StoreError as failure:
                raise Refused(f"The scan of '{name}' stopped: {failure}") from failure
            said.append(
                f"The library '{name}' has {found.files:,} files: "
                f"{found.added:,} the index didn't know, {found.changed:,} changed, {found.removed:,} gone."
            )
        return "\n".join(said)
    finally:
        index.close()
        await store.close()


async def serve(
    arguments: argparse.Namespace,
    client: httpx.AsyncClient | None = None,
    made: Callable[[object], None] | None = None,
) -> str:
    """The server, until it's stopped. `made` is given the uvicorn server before it starts, for a test."""
    # Here and not at the top: `setup` and `users` shouldn't wait for a web framework to load.
    import uvicorn

    from .api.app import Settings, create_app
    from .index.sqlite import SqliteIndex

    names, state = _libraries(arguments), _state(arguments)
    if bool(arguments.certfile) != bool(arguments.keyfile):
        raise Refused("--certfile and --keyfile go together")
    if arguments.folder_limit < 1:
        raise Refused("--folder-limit is at least 1")
    token = read_events_token(arguments.events_token_file)
    store = _store(arguments, client, arguments.store_public_url)
    index = SqliteIndex(state / INDEX_FILE)
    try:
        log = logging.getLogger("usdcc_assetserver")
        libraries = Libraries(store, index, names, scan_hours=arguments.scan_hours)
        await _checked(libraries)
        # Those added over the API. One that's gone from the store keeps no other from being served.
        added = Added(state / LIBRARIES_FILE, fixed=names)
        try:
            for name in added.names():
                try:
                    await Libraries(store, index, [name]).check()
                except (NoLibrary, StoreError) as failure:
                    log.warning("The library '%s' isn't served: %s", name, failure)
                    continue
                libraries.add(name)
        except BadAdded as failure:
            raise Refused(str(failure)) from failure
        if not libraries.names:
            log.warning("No library is served yet: --library <name>, or add one on the server's page")
        if not token:
            log.warning("No token for the store's events is set: the index only follows the store by scans")
        if not Users(state / USERS_FILE).all():
            log.warning("No user has a token yet: `usdcc-assetserver users add <name> --state %s`", state)
        settings = Settings(
            events_token=token,
            folder_limit=arguments.folder_limit,
            public_url=arguments.public_url.rstrip("/"),
            events=arguments.events,
        )
        app = create_app(libraries, Users(state / USERS_FILE), settings, added)
        server = uvicorn.Server(
            uvicorn.Config(
                app,
                host=arguments.host,
                port=arguments.port,
                ssl_certfile=arguments.certfile or None,
                ssl_keyfile=arguments.keyfile or None,
                server_header=False,
                log_level=arguments.log_level,
            )
        )
        if made is not None:
            made(server)
        await server.serve()
        if not server.started:
            raise Refused("The server didn't start. What's above says why")
        return "The server has stopped."
    finally:
        index.close()
        await store.close()


def _said(labels: LabelList, library: str) -> str:
    """The list as lines, one for a label."""
    if not labels.kinds:
        return f"The library '{library}' has no labels."
    wide = max(len(kind.name) for kind in labels.kinds)
    lines = [
        "  ".join(
            part
            for part in (
                kind.name.ljust(wide),
                "unique" if kind.unique else "shared",
                f"needs {kind.needs}".ljust(len("needs labels")),
                kind.color,
                "retired" if kind.retired else "",
                kind.description,
            )
            if part
        )
        for kind in labels.kinds
    ]
    if not labels.etag:
        lines.insert(0, f"The library '{library}' has no list of its own, and so:")
    return "\n".join(lines)


def _changed(kinds: list[Kind], arguments: argparse.Namespace) -> tuple[list[Kind], str]:
    """The list after `labels add|retire|remove`, and what to say when it's written."""
    name = arguments.name
    at = next((place for place, kind in enumerate(kinds) if kind.name == name), None)
    if arguments.labels_command == "add":
        was = kinds[at] if at is not None else Kind(name)
        now = Kind(
            name,
            was.description if arguments.description is None else arguments.description.strip(),
            was.unique if arguments.unique is None else arguments.unique,
            arguments.needs or was.needs,
            was.color if arguments.color is None else ("" if arguments.color == "none" else arguments.color),
            retired=False,
        )
        if at is None:
            return [*kinds, now], f"'{name}' is a label of '{arguments.library}' now."
        return [*kinds[:at], now, *kinds[at + 1 :]], f"'{name}' is changed."
    if at is None:
        raise Refused(f"'{name}' isn't a label of the library '{arguments.library}'")
    if arguments.labels_command == "retire":
        was = kinds[at]
        retired = Kind(was.name, was.description, was.unique, was.needs, was.color, retired=True)
        return [*kinds[:at], retired, *kinds[at + 1 :]], (
            f"'{name}' is retired: it stays where it is, and isn't put on any more."
        )
    return [*kinds[:at], *kinds[at + 1 :]], f"'{name}' is off the list."


async def labels(arguments: argparse.Namespace, client: httpx.AsyncClient | None = None) -> str:
    """The list of a library's labels: what it is, a label more or changed, one retired, one less."""
    from .index.sqlite import SqliteIndex

    name = arguments.library
    refusal = why_not_a_name(name)
    if refusal:
        raise Refused(refusal)
    listing = arguments.labels_command == "list"
    # A change asks the server's index what the library's revisions have, after a scan, so it's
    # asked of what the store has now. A listing asks nothing of it.
    store = _store(arguments, client)
    index = SqliteIndex(":memory:" if listing else _state(arguments) / INDEX_FILE)
    try:
        libraries = Libraries(store, index, [name], scan_hours=0)
        await _checked(libraries)
        lists = LabelLists(store, index)
        try:
            found = await lists.read(name)
            if listing:
                return _said(found, name)
            kinds, said = _changed(list(found.kinds), arguments)
            await libraries.scan(name)
            await lists.write(name, kinds, base=found.etag)
        except LabelRefused as refused:
            raise Refused(refused.message) from refused
        except StoreError as failure:
            raise Refused(failure.message if failure.status == 0 else f"The store refused: {failure}") from failure
        return said
    finally:
        index.close()
        await store.close()


def users(arguments: argparse.Namespace) -> str:
    """The logins: a user and a token more, who there is, a user less."""
    known = Users(_state(arguments) / USERS_FILE)
    try:
        if arguments.users_command == "add":
            rights = [right.strip() for right in arguments.may.split(",") if right.strip()]
            if arguments.library and not rights:
                rights = ["read"]
            token = known.add(arguments.name, arguments.library, rights)
            # The token alone on the output, for a script; what it is, beside it.
            print(
                f"A token for '{arguments.name}'. It's shown this once, and the server keeps only its hash:",
                file=sys.stderr,
            )
            return token
        if arguments.users_command == "remove":
            if not known.remove(arguments.name):
                raise Refused(f"There's no user '{arguments.name}'")
            return f"'{arguments.name}' and their tokens are gone."
        lines = []
        for user in known.all():
            may = "; ".join(
                f"{library}: {', '.join(sorted(rights))}" for library, rights in sorted(user.libraries.items())
            )
            tokens = "1 token" if user.tokens == 1 else f"{user.tokens} tokens"
            lines.append(f"{user.name}  ({tokens})  {may or 'may do nothing yet'}")
        return "\n".join(lines) or "No users yet."
    except BadUsers as failure:
        raise Refused(str(failure)) from failure


def parser() -> argparse.ArgumentParser:
    top = argparse.ArgumentParser(prog="usdcc-assetserver", description="The asset server of usdcc.")
    top.add_argument("--version", action="version", version=f"usdcc-assetserver {__version__}")
    commands = top.add_subparsers(dest="command", required=True, metavar="<command>")

    def of_the_store(command: argparse.ArgumentParser) -> None:
        command.add_argument(
            "--store", required=True, metavar="URL", help="the store's S3 address: http://127.0.0.1:9000"
        )
        command.add_argument(
            "--store-keys", default="", metavar="FILE", help='a JSON file with "access_key" and "secret_key"'
        )
        command.add_argument("--region", default="us-east-1", help="the store's region (us-east-1)")

    def of_the_state(command: argparse.ArgumentParser) -> None:
        command.add_argument(
            "--state", required=True, metavar="FOLDER", help="where the server keeps its index and its users"
        )

    made = commands.add_parser("setup", help="make a library in the store", description="Makes a library in the store.")
    of_the_store(made)
    made.add_argument("--library", required=True, metavar="NAME", help="the library's name, which is its bucket's")
    made.add_argument(
        "--events",
        default="",
        metavar="ARN",
        help="the store's name for the webhook its changes go to: arn:rustfs:sqs:us-east-1:primary:webhook",
    )
    made.add_argument(
        "--origin",
        default="",
        metavar="URL",
        help="the server's address in a browser, whose page may then upload: https://assets.studio.local:8443",
    )

    served = commands.add_parser("serve", help="run the server", description="Runs the server until it's stopped.")
    of_the_store(served)
    of_the_state(served)
    served.add_argument(
        "--library",
        action="append",
        metavar="NAME",
        help="a library to serve; once for each. Those added on the server's page are served too",
    )
    served.add_argument(
        "--events", default="", metavar="ARN", help="as for setup, for the libraries made on the server's page"
    )
    served.add_argument("--host", default="0.0.0.0", help="the address to listen on (every one)")  # noqa: S104
    served.add_argument("--port", type=int, default=8443, help="the port to listen on (8443)")
    served.add_argument(
        "--store-public-url",
        default="",
        metavar="URL",
        help="the store's address as artists' machines reach it, when it isn't --store: signed URLs name it",
    )
    served.add_argument(
        "--public-url", default="", metavar="URL", help="this server's address as clients reach it, behind a proxy"
    )
    served.add_argument(
        "--events-token-file", default="", metavar="FILE", help="a file with the token the store sends with its events"
    )
    served.add_argument("--certfile", default="", metavar="FILE", help="a certificate, for HTTPS without a proxy")
    served.add_argument("--keyfile", default="", metavar="FILE", help="its key")
    served.add_argument(
        "--folder-limit", type=int, default=1000, metavar="N", help="the most entries of a folder in one answer (1000)"
    )
    served.add_argument(
        "--log-level", default="info", choices=["debug", "info", "warning", "error"], help="how much it says (info)"
    )
    served.add_argument(
        "--scan-hours", type=float, default=24.0, metavar="H", help="how often the store is scanned (24); 0 for never"
    )

    scanned = commands.add_parser(
        "scan", help="make the index equal to the store", description="Makes the server's index equal to the store."
    )
    of_the_store(scanned)
    of_the_state(scanned)
    scanned.add_argument("--library", required=True, action="append", metavar="NAME", help="a library; once for each")

    logins = commands.add_parser(
        "users", help="the logins", description="Who may use the server, and with which token."
    )
    which = logins.add_subparsers(dest="users_command", required=True, metavar="<add|list|remove>")
    added = which.add_parser("add", help="a new token for a user, who is made if new")
    added.add_argument("name")
    of_the_state(added)
    added.add_argument("--library", default="", metavar="NAME", help="a library, or '*' for all of them")
    added.add_argument(
        "--may", default="", metavar="RIGHTS", help=f"what they may do there, with commas: {', '.join(RIGHTS)} (read)"
    )
    of_the_state(which.add_parser("list", help="the users, and what each may do"))
    removed = which.add_parser("remove", help="a user and their tokens, gone")
    removed.add_argument("name")
    of_the_state(removed)

    listed = commands.add_parser(
        "labels",
        help="the labels a library has",
        description="The list of the labels a library has for its revisions. Only these can be put on one.",
    )
    what = listed.add_subparsers(dest="labels_command", required=True, metavar="<list|add|retire|remove>")

    def of_a_library(command: argparse.ArgumentParser, changes: bool) -> None:
        of_the_store(command)
        command.add_argument("--library", required=True, metavar="NAME", help="the library")
        if changes:
            of_the_state(command)

    of_a_library(what.add_parser("list", help="the labels, in the order they're shown"), False)
    more = what.add_parser(
        "add",
        help="a label more; one that's there is changed, and a retired one comes back",
        description="Adds a label to the end of the list, or changes the one of that name: only what's given.",
    )
    more.add_argument("name")
    of_a_library(more, True)
    kinds = more.add_mutually_exclusive_group()
    kinds.add_argument(
        "--unique", dest="unique", action="store_true", default=None, help="on one revision of a file at a time"
    )
    kinds.add_argument(
        "--shared",
        dest="unique",
        action="store_false",
        default=None,
        help="on as many as it's put on (as a new one is)",
    )
    more.add_argument("--needs", choices=NEEDS, default=None, help="the right to put it on and take it off (labels)")
    more.add_argument("--description", default=None, metavar="TEXT", help="what it means, for a tooltip")
    more.add_argument("--color", choices=(*COLORS, "none"), default=None, help="the color it's drawn in")
    retired = what.add_parser("retire", help="a label that stays where it is, and isn't put on any more")
    retired.add_argument("name")
    of_a_library(retired, True)
    less = what.add_parser("remove", help="a label off the list, when no revision has it")
    less.add_argument("name")
    of_a_library(less, True)
    return top


async def run(arguments: argparse.Namespace, client: httpx.AsyncClient | None = None) -> str:
    if arguments.command == "serve":
        return await serve(arguments, client)
    if arguments.command == "scan":
        return await scan(arguments, client)
    if arguments.command == "labels":
        return await labels(arguments, client)
    # The name first: it needs neither the keys nor the store to be wrong.
    origin = arguments.origin.rstrip("/")
    refusal = why_not_a_name(arguments.library) or (why_not_an_origin(origin) if origin else "")
    if refusal:
        raise Refused(refusal)
    store = _store(arguments, client)
    try:
        return await setup(store, arguments.library, arguments.events, origin)
    finally:
        await store.close()


def _say_what_happens(level: str) -> None:
    """The server's own log, beside uvicorn's and in its form. Not the root's: that's other packages' too."""
    log = logging.getLogger("usdcc_assetserver")
    if not log.handlers:
        handler = logging.StreamHandler()
        handler.setFormatter(logging.Formatter("%(levelname)s:     %(message)s"))
        log.addHandler(handler)
        log.propagate = False
    log.setLevel(level.upper())


def main(argv: Sequence[str] | None = None) -> int:
    arguments = parser().parse_args(argv)
    if arguments.command == "serve":
        _say_what_happens(arguments.log_level)
    try:
        print(users(arguments) if arguments.command == "users" else asyncio.run(run(arguments)))
    except Refused as refusal:
        print(refusal, file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 130
    return 0


if __name__ == "__main__":
    sys.exit(main())
