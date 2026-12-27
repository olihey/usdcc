"""Lists the USD plugin packs a usdcc release needs that aren't published yet.

A release takes, for each platform, the packs of the standard set and the published
ones of the optional and the local set (tools/fetch_usd.py --require-packs --optional).
Those of the local set (Arnold, RenderMan) are built outside this repository and attached
by hand (docs/in-progress/ARNOLD_CI.md §7), so a change to a pin or to the pack tools
leaves them missing until someone does. This names every missing one at once, for all
platforms and from any machine:

    python tools/ci/missing_packs.py

It exits with 1 when any is missing. deps-usd-plugins.yml runs it on master once it has
built its own packs, and release.yml before it builds anything. --github prints the
missing packs as errors of the workflow run. It asks GitHub with gh, which needs a login.
"""

from __future__ import annotations

import argparse
import contextlib
import os
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from _common import REPO, fail, pack_published  # noqa: E402
import usd_asset  # noqa: E402
import usd_plugin_asset  # noqa: E402

DEFAULT_REPOSITORY = "olihey/usdcc"


@contextlib.contextmanager
def naming_for(platform):
    """Has usd_plugin_asset.describe() name the packs of `platform` (win64, linux-x64, ...),
    not this machine's. Both modules read their platform from a global: they take no
    parameter for it, since usd_plugin_asset.py is hashed into every pack's name, and a
    change to it would have all of them built again."""
    before = usd_plugin_asset.ASSET_PLATFORM, usd_asset.PLATFORM
    usd_plugin_asset.ASSET_PLATFORM = platform
    usd_asset.PLATFORM = usd_plugin_asset.CI_PLATFORMS[platform][0]
    try:
        yield
    finally:
        usd_plugin_asset.ASSET_PLATFORM, usd_asset.PLATFORM = before


def required_packs(platform):
    """The assets (usd_plugin_asset.describe()) a release needs on `platform`."""
    with naming_for(platform):
        packs = []
        for file in sorted(usd_plugin_asset.PINS.glob("*.json")):
            spec = usd_plugin_asset.load(file.stem)
            if platform in spec["platforms"] and (spec["set"] == "standard" or pack_published(spec, platform)):
                packs.append(usd_plugin_asset.describe(file.stem))
        return packs


def missing_packs(published):
    """The assets a release needs on any platform whose zip isn't among the names `published`."""
    return [asset for platform in usd_plugin_asset.CI_PLATFORMS for asset in required_packs(platform)
            if asset["zip"] not in published]


def published_names(tag, repository):
    """The names of the files attached to the release `tag`, those still uploading left out."""
    result = subprocess.run(
        ["gh", "release", "view", tag, "--repo", repository, "--json", "assets",
         "--jq", '.assets[] | select(.state == "uploaded") | .name'], capture_output=True, text=True)
    if result.returncode:
        fail(f"Couldn't read the release {tag} of {repository}: {result.stderr.strip()}")
    return set(result.stdout.split())


def advice(asset):
    """What attaches a missing pack."""
    if asset["set"] == "local":
        return ("run the pack's own workflow for this commit and copy its zip here "
                "(docs/in-progress/ARNOLD_CI.md §7)")
    return "run the USD plugins workflow (deps-usd-plugins.yml) for this commit"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--github", action="store_true", help="print the missing packs as errors of the workflow run")
    parser.add_argument("--repository", default=os.environ.get("GITHUB_REPOSITORY") or DEFAULT_REPOSITORY,
                        help=f"the GitHub repository whose releases hold them (default: {DEFAULT_REPOSITORY})")
    args = parser.parse_args(argv)

    tag = usd_asset.describe(REPO / "deps/usd.json")["tag"]
    missing = missing_packs(published_names(tag, args.repository))
    if not missing:
        print(f"Every pack a release needs is in {tag}.")
        return 0
    print(f"{len(missing)} pack(s) a release needs aren't in {tag} of {args.repository}:")
    for asset in missing:
        message = f"{asset['zip']}: {advice(asset)}"
        print(f"::error title=Missing pack::{message}" if args.github else f"  {message}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
