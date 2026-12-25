"""Names the prebuilt pack of a USD plugin that deps/usd-plugins/<name>.json pins.

A pack is a zip built against the prebuilt OpenUSD asset and unzipped over it
(docs/USD_PLUGINS.md). Its name carries a hash of the pin, the patches it lists,
tools/build_usd_plugin.py, this script and the OpenUSD asset's name, so a change
to any of them, a new OpenUSD included, gives a new pack and a stale one is never
used. Line endings are normalised before hashing. The pack is attached to the
OpenUSD asset's own release, so one release holds an OpenUSD and everything
built against it.

Prints the result as JSON, and with --github-output also appends it to
$GITHUB_OUTPUT for later workflow steps:
  pack      the pack's name, as in deps/usd-plugins/<pack>.json
  name      usdplugin-<pack>-<short commit>-<hash>-<platform>-py313
  zip       <name>.zip
  tag      the OpenUSD asset's release
  usd_zip   the OpenUSD asset the pack is built against
  commit, repository, python, license, set
  publish   false when the pin says "publish": false: CI then builds and checks the
            pack but doesn't attach it to the release

    python tools/ci/usd_plugin_asset.py adobe-fileformats

--matrix prints, instead, the packs CI builds for each platform (those that list
it and aren't in the "local" set) as JSON lists, and the jobs for a workflow's
matrices, a pack on a platform each, with the runner that builds it:
  win64, win-arm64, linux-x64, linux-arm64, macos-arm64
  windows, linux, macos   [{"pack", "platform", "arch", "runner"}, ...]
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from _common import ASSET_PLATFORM, REPO, fail, normalized_text, report, short_hash  # noqa: E402
import usd_asset  # noqa: E402

PINS = REPO / "deps/usd-plugins"
# The platforms CI builds packs for: (system, arch, GitHub's runner). Windows x64 is
# pinned to the toolset OpenUSD was built with; arm64 has only Visual Studio 2026.
CI_PLATFORMS = {
    "win64": ("windows", "x64", "windows-2022"),
    "win-arm64": ("windows", "arm64", "windows-11-arm"),
    "linux-x64": ("linux", "x64", "ubuntu-24.04"),
    "linux-arm64": ("linux", "arm64", "ubuntu-24.04-arm"),
    "macos-arm64": ("macos", "arm64", "macos-26"),
}
SETS = ("standard", "optional", "local")
_KEYS = {"repository", "commit", "version", "submodules", "patches", "downloads", "sdks", "cmake", "targets",
         "install_prefix", "install_components", "licenses", "platforms", "license", "set", "publish", "check",
         "hook", "preloaded", "project", "renderer_hints"}
_REQUIRED = {"repository", "commit", "platforms", "license", "set"}


def pin_file(pack):
    return PINS / f"{pack}.json"


def patch_file(patch):
    """A pin's patch: a path, or {"patch": path, "in": a submodule's folder}."""
    return patch["patch"] if isinstance(patch, dict) else patch


def load(pack):
    """deps/usd-plugins/<pack>.json, checked: a misspelt key would otherwise be
    ignored without a word."""
    file = pin_file(pack)
    if not file.is_file():
        known = ", ".join(sorted(path.stem for path in PINS.glob("*.json"))) or "none"
        fail(f"No pack '{pack}' ({file} doesn't exist). Packs: {known}")
    spec = json.loads(file.read_text(encoding="utf-8-sig"))
    unknown = sorted(set(spec) - _KEYS)
    if unknown:
        fail(f"{file}: unknown key(s) {', '.join(unknown)}")
    missing = sorted(_REQUIRED - set(spec))
    if missing:
        fail(f"{file}: missing {', '.join(missing)}")
    if "cmake" not in spec and "hook" not in spec:
        fail(f"{file}: needs \"cmake\", or a \"hook\" that builds it")
    for name in spec.get("renderer_hints", {}):
        if not (PINS / "hints" / name).is_file():
            fail(f"{file}: \"renderer_hints\" names {name}, which isn't in {PINS / 'hints'}")
    if spec.get("project") and not (PINS / spec["project"] / "CMakeLists.txt").is_file():
        fail(f"{file}: \"project\" names {spec['project']}, which has no CMakeLists.txt in {PINS}")
    if spec["set"] not in SETS:
        fail(f"{file}: \"set\" is '{spec['set']}', not one of {', '.join(SETS)}")
    return spec


def describe(pack):
    """The asset the pack's pin describes, as report() takes it."""
    spec = load(pack)
    usd = usd_asset.describe(REPO / "deps/usd.json")
    patches = [PINS / patch_file(patch) for patch in spec.get("patches", [])]
    if spec.get("hook"):
        patches.append(PINS / spec["hook"])
    if spec.get("project"):
        patches += sorted(file for file in (PINS / spec["project"]).rglob("*") if file.is_file())
    # The renderer hints it carries: a change to them is a new pack.
    patches += [PINS / "hints" / name for name in spec.get("renderer_hints", {})]

    hashed = f"usd={usd['base']}\n"
    for file in usd_asset.platform_patches(REPO / "deps"):
        hashed += normalized_text(file)
    for file in [pin_file(pack), *patches, REPO / "tools/build_usd_plugin.py", Path(__file__)]:
        if not file.is_file():
            fail(f"{pin_file(pack)} lists a patch that doesn't exist: {file}")
        hashed += normalized_text(file)

    python = usd["python"].split(".")
    suffix = f"{ASSET_PLATFORM}-py{python[0]}{python[1]}"
    name = f"usdplugin-{pack}-{spec['commit'][:9]}-{short_hash(hashed, 4)}-{suffix}"
    return {
        "pack": pack,
        "name": name,
        "zip": f"{name}.zip",
        "tag": usd["tag"],
        "usd_zip": usd["zip"],
        "commit": spec["commit"],
        "repository": spec["repository"],
        "python": usd["python"],
        "license": spec["license"],
        "set": spec["set"],
        # false: CI builds and checks the pack, and keeps it as a workflow artifact.
        "publish": str(bool(spec.get("publish", True))).lower(),
    }


def ci_packs(platform=ASSET_PLATFORM):
    """The packs CI builds for `platform` (win64, linux-x64, ...)."""
    packs = []
    for file in sorted(PINS.glob("*.json")):
        spec = load(file.stem)
        if platform in spec["platforms"] and spec["set"] != "local":
            packs.append(file.stem)
    return packs


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("pack", nargs="?", help="the pack to name, as in deps/usd-plugins/<pack>.json")
    parser.add_argument("--matrix", action="store_true",
                        help="list the packs CI builds instead, per platform, and the jobs per system")
    parser.add_argument("--github-output", action="store_true", help="also append the result to $GITHUB_OUTPUT")
    args = parser.parse_args(argv)
    if args.matrix:
        result = {platform: json.dumps(ci_packs(platform)) for platform in CI_PLATFORMS}
        for system in ("windows", "linux", "macos"):
            result[system] = json.dumps([
                {"pack": pack, "platform": platform, "arch": arch, "runner": runner}
                for platform, (system_of, arch, runner) in CI_PLATFORMS.items() if system_of == system
                for pack in ci_packs(platform)])
        report(result, github_output=args.github_output)
    elif args.pack:
        report(describe(args.pack), github_output=args.github_output)
    else:
        parser.error("name a pack, or pass --matrix")


if __name__ == "__main__":
    main()
