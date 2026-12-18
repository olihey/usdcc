"""Deletes master's actions caches that a newer one of the same kind replaces.

Each push to master that saves a cache saves it under a key of its own, and the runs
restore the newest one by its prefix (docs/CI.md section 4). The older ones are never
restored again, but count towards the repository's 10 GB until GitHub evicts them, and
it evicts the least recently used first, which may be a cache still in use. So after
master's build, only the newest of each kind is kept:

  vcpkg-<triplet>-<image>-<deps>-<vcpkg commit>-<run>-<attempt>   one per triplet and image
  ccache-<job>@<run>-<attempt>                                     one per job

A key of neither form is left alone. Needs GH_TOKEN with actions: write, and GITHUB_REPOSITORY.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys

KINDS = [
    re.compile(r"^(vcpkg-.+-)[0-9a-f]+-[0-9a-f]{40}-\d+-\d+$"),
    re.compile(r"^(ccache-[^@]+@)\d+-\d+$"),
]


def kind(key):
    """The prefix of the caches this one replaces or is replaced by, or None."""
    for pattern in KINDS:
        match = pattern.match(key)
        if match:
            return match.group(1)
    return None


def superseded(caches):
    """The caches of a kind that have a newer one of that kind, oldest first."""
    newest = {}
    for cache in caches:
        prefix = kind(cache["key"])
        if prefix and (prefix not in newest or cache["created_at"] > newest[prefix]["created_at"]):
            newest[prefix] = cache
    keep = {cache["id"] for cache in newest.values()}
    return sorted((cache for cache in caches if kind(cache["key"]) and cache["id"] not in keep),
                  key=lambda cache: cache["created_at"])


def gh(*arguments):
    result = subprocess.run(["gh", "api", *arguments], capture_output=True, text=True)
    if result.returncode != 0:
        sys.exit(f"gh api {' '.join(arguments)} failed: {result.stderr.strip()}")
    return result.stdout


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--ref", default="refs/heads/master", help="the branch whose caches to prune")
    parser.add_argument("--dry-run", action="store_true", help="only say what would be deleted")
    args = parser.parse_args(argv)
    repo = os.environ.get("GITHUB_REPOSITORY")
    if not repo:
        sys.exit("GITHUB_REPOSITORY isn't set")

    # --slurp: --paginate alone prints one JSON document per page.
    pages = json.loads(gh(f"repos/{repo}/actions/caches?ref={args.ref}&per_page=100", "--paginate", "--slurp"))
    caches = [cache for page in pages for cache in page["actions_caches"]]
    old = superseded(caches)
    for cache in old:
        print(f"{'Would delete' if args.dry_run else 'Deleting'} {cache['key']} "
              f"({cache['size_in_bytes'] / 1e9:.2f} GB, {cache['created_at']})")
        if not args.dry_run:
            gh("--method", "DELETE", f"repos/{repo}/actions/caches/{cache['id']}")
    freed = sum(cache["size_in_bytes"] for cache in old) / 1e9
    print(f"{len(old)} of {len(caches)} cache(s) superseded, {freed:.2f} GB")


if __name__ == "__main__":
    main()
