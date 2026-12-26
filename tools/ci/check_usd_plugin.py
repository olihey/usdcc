"""Checks a USD plugin pack against the OpenUSD it was built for.

A pack (tools/build_usd_plugin.py, docs/USD_PLUGINS.md) is unzipped over an
OpenUSD install. This checks, first with the two still apart:

  - the pack holds exactly the files its usd-plugins/<pack>.json lists;
  - no file of the pack is already in the OpenUSD install, and no DLL (or .so)
    in it has the name of one there: two with one name can't both load in a
    process, and the first one wins;
  - no text file in the pack names a --forbid folder (the build's), nor the
    folder of an SDK given with --sdk: a pack says nothing of where it was built;
  - with the check's "libraries" (names without "lib", the extension or a
    version), every library the pack has outside plugin/ is one of them: only
    what the pin names ships, so nothing a build happens to install comes along.

Then it copies the pack over the install and, in a fresh Python with nothing of
this machine's environment, does what the pin's "check" asks:

  - "plugins": OpenUSD finds each one, inside the install, and loads it, so
    every DLL it depends on is there;
  - "extensions": each has a file format;
  - "renderers": OpenUSD lists each as a render delegate. It isn't created: a
    path tracer's needs a GPU, which a hosted runner doesn't have;
  - "nodes": Sdr has each of these, by shading system;
  - "open": each file opens as a stage with that many prims of each type;
  - "render": each file renders with that delegate, through UsdImaging without a
    GPU, into a picture whose mean (0 to 1) is at least "min_mean", and whose red is
    at least "min_red_over_green" times its green, or its green "min_green_over_red"
    times its red, if that's given. "min_alpha" and "max_alpha" are for the mean of its
    alpha: a renderer that draws only black lines has a mean of 0 however many there are.
    For a CPU renderer, which a hosted runner can run. --no-render leaves these out, and says
    so: for a renderer that needs a licence to render at all (RenderMan), where
    there is none.

A pack that is off unless the user turns it on (Arnold's, in plugin/arnold)
names its folder in "plugin_folders", which the check puts on
PXR_PLUGINPATH_NAME, and a library it needs that isn't in the pack in
"preload" (a list, or {platform: list}), which is loaded by its full path
first, as usdcc does: "{arnold}" there is the folder given with --sdk
arnold=<folder>. "environment" ({name: value}, or {platform: {name: value}})
sets variables for the check, an SDK's folder allowed as in "preload", and
"{usd}" for the OpenUSD install the pack is copied into (PrismRT is told where
MaterialX's libraries are); a list of folders goes before what the variable has
(PATH). RenderMan's plugins find
RenderMan by RMANTREE, and need its libprman: on Windows on PATH, elsewhere
loaded first ("preload"), as its own loader plugin does before it loads hdPrman.

--usd is changed by this (the pack is copied into it), so pass a throwaway copy
of the OpenUSD asset.

    python tools/ci/check_usd_plugin.py adobe-fileformats --usd C:\\t\\usd --pack C:\\t\\pack --forbid C:\\b
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import sysconfig
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from _common import ASSET_PLATFORM, MACOS, REPO, WINDOWS, copy_tree, fail  # noqa: E402
import usd_plugin_asset  # noqa: E402

MANIFEST_DIR = "usd-plugins"

# Runs in the fresh Python. Prints a line per check and exits 1 if one failed.
_RUNNER = r"""
import ctypes, json, os, sys
install, spec = sys.argv[1], json.loads(sys.argv[2])
failed = []
def check(ok, what):
    print(("  ok    " if ok else "  FAIL  ") + what, flush=True)
    if not ok:
        failed.append(what)
for library in spec.get("preload", []):
    try:
        # LOAD_WITH_ALTERED_SEARCH_PATH: its own DLLs from its own folder.
        ctypes.WinDLL(library, winmode=0x8) if os.name == "nt" else ctypes.CDLL(library, mode=ctypes.RTLD_GLOBAL)
        check(True, f"{library} loads")
    except OSError as error:
        check(False, f"{library} loads ({error})")
from pxr import Plug, Sdf, Tf, Usd
inside = os.path.normcase(os.path.realpath(install)) + os.sep
for name in spec.get("plugins", []):
    plugin = Plug.Registry().GetPluginWithName(name)
    check(plugin is not None, f"OpenUSD finds the plugin {name}")
    if plugin is None:
        continue
    check(os.path.normcase(os.path.realpath(plugin.path)).startswith(inside), f"{name} is the install's ({plugin.path})")
    loaded = False
    try:
        loaded = plugin.Load()
    except Exception as error:
        print(f"        {error}")
    check(loaded, f"{name} loads")
for extension in spec.get("extensions", []):
    check(Sdf.FileFormat.FindByExtension(extension) is not None, f".{extension} has a file format")
if spec.get("renderers"):
    # From the plugins' own descriptions, which is where Hydra lists them from too.
    listed = {found.typeName for found in Plug.Registry.GetAllDerivedTypes(Tf.Type.FindByName("HdRendererPlugin"))}
    for renderer in spec["renderers"]:
        check(renderer in listed, f"{renderer} is among the render delegates ({len(listed)} listed)")
if spec.get("nodes"):
    from pxr import Sdr
    known = {(node.GetShadingSystem(), node.GetIdentifier()) for node in Sdr.Registry().GetAllShaderNodes() if node.IsValid()}
    for system, names in spec["nodes"].items():
        for name in names:
            check((system, name) in known, f"Sdr has the {system} node {name}")
for entry in spec.get("open", []):
    try:
        stage = Usd.Stage.Open(entry["file"])
    except Exception as error:
        print(f"        {error}")
        stage = None
    check(bool(stage), f"{os.path.basename(entry['file'])} opens")
    if not stage:
        continue
    counts = {}
    for prim in stage.Traverse():
        counts[prim.GetTypeName()] = counts.get(prim.GetTypeName(), 0) + 1
    for type_name, wanted in entry.get("prims", {}).items():
        check(counts.get(type_name, 0) == wanted,
              f"{os.path.basename(entry['file'])} has {wanted} {type_name} (found {counts.get(type_name, 0)})")
for entry in spec.get("render", []):
    import struct, tempfile, time, zlib
    from pxr import UsdAppUtils, UsdGeom
    name = f"{os.path.basename(entry['file'])} with {entry['renderer']}"
    picture = os.path.join(tempfile.mkdtemp(), "render.png")
    try:
        stage = Usd.Stage.Open(entry["file"])
        camera = next(UsdGeom.Camera(prim) for prim in stage.Traverse() if prim.IsA(UsdGeom.Camera))
        recorder = UsdAppUtils.FrameRecorder(entry["renderer"], False)
        recorder.SetImageWidth(320)
        started = time.time()
        recorder.Record(stage, camera, Usd.TimeCode.Default(), picture)
        seconds = time.time() - started
        # The PNG's mean, read here: the check has nothing but OpenUSD.
        data = open(picture, "rb").read()
        offset, chunks, header = 8, b"", None
        while offset < len(data):
            length, kind = struct.unpack(">I4s", data[offset:offset + 8])
            body = data[offset + 8:offset + 8 + length]
            header = body if kind == b"IHDR" else header
            chunks += body if kind == b"IDAT" else b""
            offset += 12 + length
        width, height, depth, colour = struct.unpack(">IIBB", header[:10])
        channels = {0: 1, 2: 3, 4: 2, 6: 4}[colour]
        raw, stride, rows, previous = zlib.decompress(chunks), width * channels, [], bytearray(width * channels)
        for row in range(height):
            kind, line = raw[row * (stride + 1)], bytearray(raw[row * (stride + 1) + 1:(row + 1) * (stride + 1)])
            for i in range(stride):
                left = line[i - channels] if i >= channels else 0
                up, corner = previous[i], previous[i - channels] if i >= channels else 0
                guess = (left if abs(up - corner) <= min(abs(left - corner), abs(left + up - 2 * corner)) and
                         abs(left + up - corner - left) <= abs(left + up - corner - up) else
                         up if abs(left + up - corner - up) <= abs(left + up - corner - corner) else corner)
                line[i] = (line[i] + (0, left, up, (left + up) // 2, guess)[kind]) & 255
            rows.append(line)
            previous = line
        colour_channels = min(channels, 3)
        total = sum(line[i] for line in rows for i in range(stride) if i % channels < colour_channels)
        mean = total / (width * height * colour_channels * 255.0)
        check(mean >= entry.get("min_mean", 0.0), f"{name} renders ({width}x{height}, mean {mean:.3f}, {seconds:.1f} s)")
        if "min_alpha" in entry or "max_alpha" in entry:
            # A picture without an alpha is opaque.
            opaque = sum(sum(line[channels - 1::channels]) for line in rows) / (width * height * 255.0) if channels in (2, 4) else 1.0
            check(entry.get("min_alpha", 0.0) <= opaque <= entry.get("max_alpha", 1.0),
                  f"{name} covers as much of the picture as it should (mean alpha {opaque:.3f})")
        if "min_red_over_green" in entry:
            # A colour a renderer's fallback material wouldn't have: its own network was read.
            red = sum(line[i] for line in rows for i in range(0, stride, channels))
            green = sum(line[i] for line in rows for i in range(1, stride, channels)) if channels >= 3 else red
            ratio = red / max(green, 1)
            check(ratio >= entry["min_red_over_green"], f"{name} is as red as its material (red {ratio:.2f} times green)")
        if "min_green_over_red" in entry:
            # The same for a renderer whose fallback is magenta, which is as red as any red.
            red = sum(line[i] for line in rows for i in range(0, stride, channels))
            green = sum(line[i] for line in rows for i in range(1, stride, channels)) if channels >= 3 else red
            ratio = green / max(red, 1)
            check(ratio >= entry["min_green_over_red"], f"{name} is as green as its material (green {ratio:.2f} times red)")
    except Exception as error:
        check(False, f"{name} renders ({error})")
sys.exit(1 if failed else 0)
"""


def _files(folder):
    folder = Path(folder)
    return sorted(file.relative_to(folder).as_posix() for file in folder.rglob("*") if file.is_file())


def _is_library(name):
    name = name.lower()
    return name.endswith((".dll", ".dylib")) or name.endswith(".so") or ".so." in name


def _library_name(file):
    """A library's name without its folder, "lib", extension and version: libfoo.so.2 is foo."""
    name = Path(file).name.split(".")[0]
    return name[3:] if name.startswith("lib") and not WINDOWS else name


def _key(text):
    """As the file system compares names: Windows ignores case."""
    return text.lower() if WINDOWS else text


def static_checks(pack, usd, pack_dir, forbidden):
    """What can be told with the pack and the install still apart; the problems found."""
    problems = []
    manifest_file = pack_dir / MANIFEST_DIR / f"{pack}.json"
    if not manifest_file.is_file():
        fail(f"{pack_dir} isn't a {pack} pack: no {MANIFEST_DIR}/{pack}.json")
    manifest = json.loads(manifest_file.read_text(encoding="utf-8"))
    files = _files(pack_dir)
    own = f"{MANIFEST_DIR}/{pack}.json"

    listed, present = set(manifest["files"]), set(files) - {own}
    for file in sorted(listed - present):
        problems.append(f"listed in {own} but missing: {file}")
    for file in sorted(present - listed):
        problems.append(f"not listed in {own}: {file}")

    usd_files = _files(usd)
    in_usd = {_key(file) for file in usd_files}
    usd_libraries = {_key(Path(file).name): file for file in usd_files if _is_library(file)}
    for file in files:
        if _key(file) in in_usd:
            problems.append(f"already in the OpenUSD install: {file}")
        elif _is_library(file) and _key(Path(file).name) in usd_libraries:
            problems.append(f"{file} has the name of the OpenUSD install's {usd_libraries[_key(Path(file).name)]}")

    allowed = usd_plugin_asset.load(pack).get("check", {}).get("libraries")
    if allowed is not None:
        for file in files:
            if _is_library(file) and not file.startswith("plugin/") and _library_name(file) not in allowed:
                problems.append(f"{file} is a library the pin's check doesn't list in \"libraries\"")

    needles = []
    for folder in forbidden:
        # As it was given too: a build writes the folder it was given, which a link
        # (macOS's /tmp) makes another than the resolved one.
        for name in dict.fromkeys([str(Path(folder).resolve()), str(Path(folder).absolute())]):
            for needle in (name.replace("\\", "/").lower(), name.replace("/", "\\").lower()):
                if needle not in needles:
                    needles.append(needle)
    for file in files if needles else []:
        data = (pack_dir / file).read_bytes()
        if b"\0" in data[:8192]:
            continue  # a binary: a DLL names its build folder (its .pdb), which nothing reads
        text = data.decode("utf-8", errors="replace").lower()
        for needle in needles:
            if needle in text:
                problems.append(f"{file} names the folder {needle}")
                break
    return problems, manifest


def clean_environment(usd):
    """Only what OpenUSD and Python need to start, so nothing of the machine's
    (another OpenUSD on PATH, a PYTHONPATH) can stand in for a missing file."""
    python_dir = str(Path(sys.executable).resolve().parent)
    # Where OpenUSD's build puts its bindings has changed between versions.
    bindings = [folder for pattern in ("lib/site-packages", "lib/python", "lib/python*/site-packages")
                for folder in sorted(usd.glob(pattern)) if (folder / "pxr" / "__init__.py").is_file()]
    if not bindings:
        fail(f"No pxr Python package in {usd / 'lib'}: the check needs an OpenUSD built with Python")
    environment = {"PYTHONPATH": str(bindings[0])}
    if WINDOWS:
        system_root = os.environ.get("SystemRoot", r"C:\Windows")
        environment["PATH"] = os.pathsep.join(
            [str(usd / "bin"), str(usd / "lib"), python_dir, rf"{system_root}\System32", system_root])
        for name in ("SystemRoot", "SystemDrive", "TEMP", "TMP", "USERPROFILE", "LOCALAPPDATA", "APPDATA"):
            if name in os.environ:
                environment[name] = os.environ[name]
    else:
        environment["PATH"] = os.pathsep.join([python_dir, "/usr/bin", "/bin"])
        environment["HOME"] = os.environ.get("HOME", "/tmp")
        # OpenUSD's libraries link this Python's libpython, which only a Python
        # that is itself linked against it has loaded already.
        library_dir = sysconfig.get_config_var("LIBDIR")
        # Not on macOS, where they link it by its place.
        if library_dir and not MACOS:
            environment["LD_LIBRARY_PATH"] = library_dir
    return environment


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("pack", help="the pack's name, as in deps/usd-plugins/<pack>.json")
    parser.add_argument("--usd", type=Path, required=True,
                        help="a throwaway copy of the OpenUSD install; the pack is copied into it")
    parser.add_argument("--pack-dir", "--pack", type=Path, required=True, dest="pack_dir", help="the pack's folder")
    parser.add_argument("--forbid", type=Path, action="append", default=[],
                        help="a folder no text file of the pack may name (the build's); repeatable")
    parser.add_argument("--sdk", action="append", default=[], metavar="NAME=FOLDER",
                        help="an SDK the pin's \"sdks\" names, for the check's \"preload\" and \"environment\"; "
                             "no text file of the pack may name its folder either; repeatable")
    parser.add_argument("--no-render", action="store_true",
                        help="leave out the pin's \"render\" checks: for a renderer that needs a licence to render "
                             "(RenderMan), on a machine without one")
    args = parser.parse_args(argv)
    sdks = {}
    forbidden = list(args.forbid)
    for entry in args.sdk:
        name, separator, folder = entry.partition("=")
        if not separator or not name or not folder:
            fail(f"--sdk {entry}: give it as <name>=<folder>")
        sdks[name] = str(Path(folder).resolve())
        forbidden.append(Path(folder))

    pack = args.pack
    spec = usd_plugin_asset.load(pack)
    usd, pack_dir = args.usd.resolve(), args.pack_dir.resolve()
    if not (usd / "pxrConfig.cmake").is_file():
        fail(f"No OpenUSD install at {usd} (no pxrConfig.cmake)")

    print(f"Checking the {pack} pack in {pack_dir} against {usd}", flush=True)
    problems, manifest = static_checks(pack, usd, pack_dir, forbidden)
    for problem in problems:
        print(f"  FAIL  {problem}")
    if problems:
        fail(f"The {pack} pack can't go over this OpenUSD install: {len(problems)} problem(s)")
    print(f"  ok    {len(manifest['files'])} files, none of them in the OpenUSD install, no DLL name twice", flush=True)

    copy_tree(pack_dir, usd)

    check = dict(spec.get("check", {}))
    check["open"] = [{**entry, "file": str(REPO / entry["file"])} for entry in check.get("open", [])]
    check["render"] = [{**entry, "file": str(REPO / entry["file"])} for entry in check.get("render", [])]
    if args.no_render:
        for entry in check["render"]:
            print(f"  skip  {Path(entry['file']).name} with {entry['renderer']} renders (--no-render)", flush=True)
        check["render"] = []
    for entry in check["open"] + check["render"]:
        if not Path(entry["file"]).is_file():
            fail(f"deps/usd-plugins/{pack}.json: no such file {entry['file']}")
    if isinstance(check.get("preload"), dict):  # by platform
        check["preload"] = check["preload"].get(ASSET_PLATFORM, [])
    variables = check.pop("environment", {})
    if any(isinstance(value, dict) for value in variables.values()):  # by platform
        variables = variables.get(ASSET_PLATFORM, {})
    named = check.get("preload", []) + [entry for value in variables.values()
                                        for entry in (value if isinstance(value, list) else [value])]
    for name in spec.get("sdks", {}):
        if name not in sdks and any(f"{{{name}}}" in entry for entry in named):
            fail(f"The {pack} pack's check needs the {spec['sdks'][name]['description']}: pass --sdk {name}=<its folder>")
    check["preload"] = [str(Path(library.format(**sdks))) for library in check.get("preload", [])]
    environment = clean_environment(usd)
    places = {**sdks, "usd": usd.as_posix()}
    for name, value in variables.items():
        if isinstance(value, list):
            folders = [str(Path(folder.format(**places))) for folder in value]
            environment[name] = os.pathsep.join(folders + ([environment[name]] if environment.get(name) else []))
        else:
            environment[name] = value.format(**places)
    if check.get("plugin_folders"):
        environment["PXR_PLUGINPATH_NAME"] = os.pathsep.join(str(usd / folder) for folder in check["plugin_folders"])
    with tempfile.TemporaryDirectory() as empty:
        # -P: not the current folder on sys.path. An empty folder as that, too.
        result = subprocess.run([sys.executable, "-P", "-c", _RUNNER, str(usd), json.dumps(check)],
                                env=environment, cwd=empty)
    if result.returncode != 0:
        fail(f"The {pack} pack failed its check ({result.returncode})")
    print(f"The {pack} pack works over {usd}{', its render not checked (--no-render)' if args.no_render else ''}.")


if __name__ == "__main__":
    main()
