"""The asset server's command (docs/ASSET_SERVER.md §4).

    usdcc-assetserver setup --store http://127.0.0.1:9000 --library show
                            [--store-keys keys.json] [--events <the store's name for its webhook>]

`setup` makes a library: its bucket in the store, with its versions kept and, with --events, its
changes reported. `serve`, `scan` and `users` come with the server itself.

The store's keys are read from --store-keys, a JSON file with "access_key" and "secret_key" that
only the server's user can read, or from USDCC_ASSETSERVER_STORE_ACCESS_KEY and
USDCC_ASSETSERVER_STORE_SECRET_KEY. They're never an argument: a command line shows in a
process list.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import os
import stat
import sys
from collections.abc import Sequence
from pathlib import Path

import httpx

from . import __version__
from .library import why_not_a_name
from .sigv4 import Keys
from .store import Store, StoreError

ACCESS_KEY_VARIABLE = "USDCC_ASSETSERVER_STORE_ACCESS_KEY"
# A variable's name, not a secret.
SECRET_KEY_VARIABLE = "USDCC_ASSETSERVER_STORE_SECRET_KEY"  # noqa: S105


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


async def setup(store: Store, library: str, events: str) -> str:
    """Makes the library, and says what's there now."""
    try:
        await store.make_library(library, events=events)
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
    return f"The library '{library}' is there: a bucket with its versions kept, and {reported}."


def parser() -> argparse.ArgumentParser:
    top = argparse.ArgumentParser(prog="usdcc-assetserver", description="The asset server of usdcc.")
    top.add_argument("--version", action="version", version=f"usdcc-assetserver {__version__}")
    commands = top.add_subparsers(dest="command", required=True, metavar="<command>")
    made = commands.add_parser("setup", help="make a library in the store", description="Makes a library in the store.")
    made.add_argument("--store", required=True, metavar="URL", help="the store's S3 address: http://127.0.0.1:9000")
    made.add_argument("--library", required=True, metavar="NAME", help="the library's name, which is its bucket's")
    made.add_argument("--store-keys", default="", metavar="FILE", help='a JSON file with "access_key" and "secret_key"')
    made.add_argument("--region", default="us-east-1", help="the store's region (us-east-1)")
    made.add_argument(
        "--events",
        default="",
        metavar="ARN",
        help="the store's name for the webhook its changes go to: arn:rustfs:sqs:us-east-1:primary:webhook",
    )
    return top


async def run(arguments: argparse.Namespace, client: httpx.AsyncClient | None = None) -> str:
    # The name first: it needs neither the keys nor the store to be wrong.
    refusal = why_not_a_name(arguments.library)
    if refusal:
        raise Refused(refusal)
    keys = read_keys(arguments.store_keys, arguments.region)
    try:
        store = Store(arguments.store, keys, client=client)
    except ValueError as failure:
        raise Refused(str(failure)) from failure
    try:
        return await setup(store, arguments.library, arguments.events)
    finally:
        await store.close()


def main(argv: Sequence[str] | None = None) -> int:
    arguments = parser().parse_args(argv)
    try:
        print(asyncio.run(run(arguments)))
    except Refused as refusal:
        print(refusal, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
