"""RTX Render's ovrtx gets its own libraries where usdcc has others of the same name.

Windows gives a library that asks for "draco.dll" the one of that name the process already has,
whatever folder it is from. ovrtx's needs functions that are only in its own, and doesn't start
without them (docs/done/RTX_RENDER.md, "Libraries of the same name").

    python tests/rtx_library_names_test.py --usd DIR [--app DIR] [--ovrtx DIR --ovstage DIR]

--usd is the OpenUSD usdcc is built with, --app the folder of usdcc.exe. Without NVIDIA's
packages only the names known to clash are looked for.
"""

import argparse
import re
import sys
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
ENGINE = REPO / "src/plugins/rtx_render_native/src/rtx_engine.cpp"
sys.path[:0] = [str(REPO / "tools"), str(REPO / "tools/ci")]
import usd_asset  # noqa: E402

# ovrtx's own OpenUSD asks for these, and has a manifest inside, which keeps the plugin's
# OwnLibraries (rtx_engine.cpp) from having a say: usdcc may not have one of the name at all.
ONLY_OVRTX = {"draco.dll"}
# The same in both, or close enough: ovrtx 0.6.0 starts and renders with usdcc's. The MDL SDK is
# the PrismRT pack's, of the version ovrtx has; ovrtx rendering beside it hasn't been tried.
SHARED = {"alembic.dll", "imath-3_1.dll", "tbb12.dll", "tbbmalloc.dll", "tbbmalloc_proxy.dll", "libmdl_sdk.dll"}

arguments = argparse.Namespace(usd=None, app=None, ovrtx=None, ovstage=None)


def kept_apart():
    """The names OwnLibraries gives ovrtx its own copy of."""
    names = re.search(r"for \(const char\* name : \{([^}]*)\}\)", ENGINE.read_text(encoding="utf-8"))
    return {name.lower() for name in re.findall(r'"([^"]+)"', names.group(1))} if names else set()


def libraries(*folders):
    return {file.name.lower() for folder in folders if folder.is_dir() for file in folder.rglob("*.dll")}


def usdcc_libraries():
    names = libraries(*(arguments.usd / part for part in ("bin", "lib", "plugin")))
    return names | (libraries(arguments.app) if arguments.app else set())


class LibraryNames(unittest.TestCase):
    def test_the_engine_names_what_it_keeps_apart(self):
        self.assertIn("openvdb.dll", kept_apart())

    def test_usdcc_has_none_that_only_ovrtx_may_have(self):
        self.assertTrue(usdcc_libraries(), f"no libraries in {arguments.usd}")
        self.assertFalse(usdcc_libraries() & ONLY_OVRTX,
                         "RTX Render can't start beside these. deps/patches/windows links draco into what uses it: "
                         "is this OpenUSD older than that?")

    def test_the_published_openusd_has_the_patch(self):
        """deps-usd.yml's Windows job applies the patches that usd_asset.py lists."""
        listed = usd_asset.describe(REPO / "deps/usd.json")["patches"].split(";")
        self.assertIn("build_usd-draco-static.patch", [Path(patch).name for patch in listed])

    def test_every_name_in_both_is_known(self):
        if not arguments.ovrtx or not arguments.ovstage:
            self.skipTest("no ovrtx and ovstage")
        theirs = libraries(arguments.ovrtx / "bin", arguments.ovstage / "bin")
        self.assertIn("ovrtx-dynamic.dll", theirs)
        self.assertFalse((usdcc_libraries() & theirs) - SHARED - kept_apart() - ONLY_OVRTX,
                         "usdcc and ovrtx both have these: see that RTX Render renders with usdcc's loaded, "
                         "then add them to SHARED here or to OwnLibraries in rtx_engine.cpp")

    def test_what_is_kept_apart_is_where_the_engine_looks(self):
        if not arguments.ovrtx:
            self.skipTest("no ovrtx")
        for name in kept_apart():
            self.assertTrue((arguments.ovrtx / "bin/plugins" / name).is_file(), name)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--usd", type=Path, required=True)
    for option in ("--app", "--ovrtx", "--ovstage"):
        parser.add_argument(option, type=Path)
    arguments, rest = parser.parse_known_args()
    unittest.main(argv=[sys.argv[0], *rest])
