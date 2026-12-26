"""How long a folder of 100,000 files takes (docs/in-progress/ASSET_SERVER.md §5.3, §16 #8). Not a test:

    USDCC_ASSETSERVER_STORE_ACCESS_KEY=… USDCC_ASSETSERVER_STORE_SECRET_KEY=… \\
        python tests/store/time_keys.py --store http://127.0.0.1:9000 [--count 100000] [--keep]

It makes a bucket of its own, writes the files into one folder of it, and times:

    the store's own listing, to the last page
    a scan into an empty index
    the API's /tree, to the last page, and the last page by itself
    the facts of one file

Then it removes the bucket, unless --keep. The numbers go into the design before anything is
built to help them.
"""

from __future__ import annotations

import argparse
import asyncio
import os
import secrets
import sys
import tempfile
import time
from pathlib import Path

import httpx

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from usdcc_assetserver.api.app import Settings, create_app
from usdcc_assetserver.auth import Users
from usdcc_assetserver.index.sqlite import SqliteIndex
from usdcc_assetserver.library import Libraries
from usdcc_assetserver.sigv4 import Keys
from usdcc_assetserver.store import Store

FOLDER = "Big"
AT_ONCE = 64


async def _many(calls: list, at_once: int = AT_ONCE) -> None:
    for first in range(0, len(calls), at_once):
        await asyncio.gather(*calls[first : first + at_once])


async def fill(store: Store, bucket: str, count: int) -> float:
    """Writes `count` small files into one folder. Answers the seconds it took."""
    began = time.perf_counter()
    for first in range(0, count, 1000):
        names = range(first, min(first + 1000, count))
        await _many([store.put_small(bucket, f"{FOLDER}/file{i:07}.usd", b"#usda 1.0\n") for i in names])
    return time.perf_counter() - began


async def measure(store: Store, bucket: str, state: Path) -> dict[str, float]:
    """The timings, in seconds, of a bucket that's filled. `state` is an empty folder."""
    timed: dict[str, float] = {}

    began = time.perf_counter()
    after, listed = "", 0
    while True:
        page = await store.list_keys(bucket, after=after)
        listed += len(page.objects)
        if not page.next:
            break
        after = page.next
    timed["the store's listing"] = time.perf_counter() - began

    index = SqliteIndex(state / "index.sqlite")
    try:
        libraries = Libraries(store, index, [bucket], scan_hours=0)
        began = time.perf_counter()
        found = await libraries.scan(bucket)
        timed["a scan into an empty index"] = time.perf_counter() - began
        if found.files != listed:
            raise RuntimeError(f"The scan found {found.files} files where the store listed {listed}")

        users = Users(state / "users.json")
        token = users.add("timer", bucket, ["read"])
        app = create_app(libraries, users, Settings())
        base = f"http://server.test/api/v1/libraries/{bucket}"
        login = {"Authorization": f"Bearer {token}"}
        async with httpx.AsyncClient(transport=httpx.ASGITransport(app=app), base_url=base, headers=login) as api:
            began = time.perf_counter()
            after, seen, last = "", 0, 0.0
            while True:
                page_began = time.perf_counter()
                answered = await api.get(f"/tree/{FOLDER}", params={"after": after} if after else {})
                answered.raise_for_status()
                last = time.perf_counter() - page_began
                seen += len(answered.json()["entries"])
                after = answered.json().get("next") or ""
                if not after:
                    break
            timed["/tree to the last page"] = time.perf_counter() - began
            timed["the last page of /tree"] = last
            if seen != listed:
                raise RuntimeError(f"/tree listed {seen} files where the store listed {listed}")

            began = time.perf_counter()
            (await api.head(f"/files/{FOLDER}/file{listed - 1:07}.usd")).raise_for_status()
            timed["the facts of one file"] = time.perf_counter() - began
    finally:
        index.close()
    timed["files"] = float(listed)
    return timed


async def empty(store: Store, bucket: str) -> None:
    """Every version in the bucket, then the bucket."""
    after = ""
    while True:
        page = await store.list_keys(bucket, after=after)
        versions = []
        for found in page.objects:
            versions += [(found.key, version.version) for version in await store.versions(bucket, found.key)]
        await _many([store.delete(bucket, key, version=version) for key, version in versions])
        if not page.next:
            break
        after = page.next
    await store.request("DELETE", f"/{bucket}")


async def run(arguments: argparse.Namespace) -> int:
    keys = Keys(
        os.environ["USDCC_ASSETSERVER_STORE_ACCESS_KEY"],
        os.environ["USDCC_ASSETSERVER_STORE_SECRET_KEY"],
        arguments.region,
    )
    store = Store(arguments.store, keys)
    bucket = f"usdcc-time-{secrets.token_hex(4)}"
    await store.make_library(bucket)
    try:
        seconds = await fill(store, bucket, arguments.count)
        print(f"{arguments.count:,} files written in {seconds:,.1f} s ({arguments.count / seconds:,.0f} a second)")
        with tempfile.TemporaryDirectory() as state:
            timed = await measure(store, bucket, Path(state))
        for what, took in timed.items():
            if what != "files":
                print(f"{took:10.3f} s  {what}")
    finally:
        if arguments.keep:
            print(f"The bucket '{bucket}' is kept.")
        else:
            await empty(store, bucket)
        await store.close()
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Times a folder of many files, on a store and on the server's index.")
    parser.add_argument("--store", required=True, metavar="URL", help="the store's S3 address")
    parser.add_argument("--region", default="us-east-1")
    parser.add_argument("--count", type=int, default=100_000, help="how many files (100000)")
    parser.add_argument("--keep", action="store_true", help="leave the bucket there")
    return asyncio.run(run(parser.parse_args()))


if __name__ == "__main__":
    sys.exit(main())
