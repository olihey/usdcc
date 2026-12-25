"""The build of the cycles pack: Cycles' Hydra render delegate, hdCycles, CPU only
(docs/USD_PLUGINS.md section 7.1).

tools/build_usd_plugin.py calls build() instead of its own configure, build and
install when deps/usd-plugins/cycles.json says "hook": "cycles.py". By then the
Cycles checkout is at the pinned commit with patches/cycles-usdcc.patch applied.

1. Blender's precompiled libraries for this platform, lib/<platform> in the checkout,
   at the commit the checkout names. That repository is several GB of Git LFS
   files; only the folders in LIBRARIES are checked out (sparse) and fetched.
   Everything else Cycles needs is the OpenUSD install's: OpenImageIO, OpenVDB,
   OpenSubdiv, TBB, OpenColorIO, OpenEXR, Imath and Embree, which Cycles is built
   against, so one copy of each is loaded.
2. Cycles' CMake build, the Hydra delegate only: no standalone cycles, no OSL, no
   Alembic. Of the GPU devices only Metal, on macOS: it needs no SDK, and compiles its
   kernels when it first renders, from the kernel sources the install puts in source/,
   which the pack has in hdCycles/resources/source, where Cycles looks (path_get("source")
   from the plugin's resources). usdcc picks the device with CYCLES_DEVICE (Settings >
   Renderers > Cycles).
3. usdcc's program that writes Cycles' shader node types as JSON (deps/usd-plugins/cycles/),
   added to that build as src/usdcc_nodes and run; tools/cycles_shaders.py turns its JSON into
   cycles_shaders.usda, the Material Editor's Cycles nodes (docs/CYCLES_NODES.md). Only the
   .usda reaches the pack.
   With it goes rendererHints.json, which lays out hdCycles' settings as Blender does
   (deps/usd-plugins/hints/HdCyclesPlugin.json, written by tools/cycles_renderer_hints.py;
   docs/RENDERER_HINTS.md section 5). The pin's "renderer_hints" puts it into the pack;
   this build says which settings of this Cycles it doesn't name.
4. Into the pack: plugin/usd/hdCycles.<dll|so|dylib> and its resources, and Open
   Image Denoise's base library, core and CPU device (bin/ on Windows,
   plugin/usd/hdCycles/lib elsewhere: an installed pack's lib is a link to usdcc's
   own libraries, so nothing of its own can be there, docs/USD_PLUGINS.md section
   10). Its GPU devices aren't taken.

Blender's third_party/atomic headers are GPL-2.0-or-later. The patch has
util/atomic.h implement the CPU atomics itself and takes the folder off the include
path; build() also deletes it from the checkout, so no file of a later Cycles can
include it unnoticed: the build fails instead (docs/USD_PLUGINS.md section 5).

Blender's library folders have no licence files: LICENCES downloads each one's at
the version Blender's lib/<platform>/deps.md names, checked by SHA-256. Returns
them as {name: folder}.
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import sysconfig
import time
import urllib.error
import urllib.request
from pathlib import Path

from _common import ASSET_PLATFORM, LINUX, MACOS, REPO, VS_ARCH, VS_GENERATOR, WINDOWS, copy_file, fail, remove_tree

# The folder of Blender's precompiled libraries for each platform.
LIB_PLATFORM = {"win64": "windows_x64", "win-arm64": "windows_arm64", "linux-x64": "linux_x64",
                "macos-arm64": "macos_arm64"}
# What Cycles takes from them: Open Image Denoise (shipped), pugixml and zstd
# (linked in), epoxy (its headers; Cycles' Hydra display driver), zlib (linked in;
# Cycles hides the system's headers once it uses these libraries, and on macOS uses
# the SDK's), and on Windows pthreads (linked in). On arm64, sse2neon, a header that
# maps the SSE intrinsics Cycles uses onto NEON.
LIBRARIES = (["openimagedenoise", "pugixml", "zstd", "epoxy"] + ([] if MACOS else ["zlib"])
             + (["pthreads"] if WINDOWS else []) + (["sse2neon"] if ASSET_PLATFORM.endswith("arm64") else []))

# Their licences, at the versions lib/<platform>/deps.md names (Blender 5.2's libraries).
LICENCES = {
    "openimagedenoise": [
        ("LICENSE.txt", "https://raw.githubusercontent.com/RenderKit/oidn/v2.5.0/LICENSE.txt",
         "cfc7749b96f63bd31c3c42b5c471bf756814053e847c10f3eb003417bc523d30"),
        ("LICENSE-third-party-programs.txt", "https://raw.githubusercontent.com/RenderKit/oidn/v2.5.0/third-party-programs.txt",
         "43905db59c86bc1de8cee0f24878d9a127c319d87c57f53f68d904043eefe98f"),
        ("LICENSE-third-party-programs-oneTBB.txt",
         "https://raw.githubusercontent.com/RenderKit/oidn/v2.5.0/third-party-programs-oneTBB.txt",
         "1634857eb058dce5278c57a832b8974190785145f4be9acdbdb511f3a0c4091c"),
    ],
    "pugixml": [("LICENSE.md", "https://raw.githubusercontent.com/zeux/pugixml/v1.10/LICENSE.md",
                 "9ddc2f8e3003601aff5a4d37f3caf3b6b60a729ebbc466bafd965cdf0883b12c")],
    "zstd": [("LICENSE", "https://raw.githubusercontent.com/facebook/zstd/v1.5.7/LICENSE",
              "7055266497633c9025b777c78eb7235af13922117480ed5c674677adc381c9d8")],
    "epoxy": [("COPYING", "https://raw.githubusercontent.com/anholt/libepoxy/1.5.10/COPYING",
               "8d5144666f9c4df9bbd69b8900086d5979259152a1060421cdcc0fb9061a1c12")],
}
if "sse2neon" in LIBRARIES:
    LICENCES["sse2neon"] = [
        ("LICENSE", "https://raw.githubusercontent.com/DLTcollab/sse2neon/227cc413fb2d50b2a10073087be96b59d5364aea/LICENSE",
         "5c347d431a555ec6e5bc9720ceba2119570357dab5203372d469be9bcce374cc")]
if "zlib" in LIBRARIES:
    LICENCES["zlib"] = [("LICENSE", "https://raw.githubusercontent.com/madler/zlib/v1.3.1/LICENSE",
                         "845efc77857d485d91fb3e0b884aaa929368c717ae8186b66fe1ed2495753243")]
if WINDOWS:
    # pthreads4w 3.0.0; this mirror has no tags, so a commit.
    LICENCES["pthreads"] = [
        ("LICENSE", "https://raw.githubusercontent.com/fwbuilder/pthreads4w/44daa2441137b90477b449663abe9755b2c9a16b/LICENSE",
         "58d1e17ffe5109a7ae296caafcadfdbe6a7d176f0bc4ab01e12a689b0499d8bd"),
        ("NOTICE", "https://raw.githubusercontent.com/fwbuilder/pthreads4w/44daa2441137b90477b449663abe9755b2c9a16b/NOTICE",
         "ab620b4fe865583cca883b258f728f7f2234802f7c1b8d74fdb6a4dd2642ae2c"),
    ]

# Open Image Denoise's libraries the pack takes: not its CUDA, HIP and SYCL devices. On
# macOS its Metal device too, so Cycles on Metal denoises on the GPU as well.
OIDN_PARTS = ("OpenImageDenoise", "OpenImageDenoise_core", "OpenImageDenoise_device_cpu") \
    + (("OpenImageDenoise_device_metal",) if MACOS else ())


def _git(*arguments, cwd, env=None, check=True):
    print("git", " ".join(arguments), flush=True)
    result = subprocess.run(["git", *arguments], cwd=cwd, env=env)
    if check and result.returncode != 0:
        fail(f"git {' '.join(arguments)} failed ({result.returncode})")
    return result.returncode


def _libraries(source, work):
    """Blender's libraries for this platform, the folders in LIBRARIES only, in the
    checkout's lib/<platform>, where Cycles' CMake looks. Returns that folder."""
    platform = LIB_PLATFORM.get(ASSET_PLATFORM) or fail(f"No Blender libraries for {ASSET_PLATFORM}")
    path = f"lib/{platform}"
    entry = subprocess.run(["git", "ls-tree", "HEAD", path], cwd=source, capture_output=True, text=True).stdout.split()
    if len(entry) < 3 or entry[1] != "commit":
        fail(f"The Cycles checkout names no commit for {path}")
    commit = entry[2]
    url = subprocess.run(["git", "config", "-f", ".gitmodules", f"submodule.{path}.url"], cwd=source,
                         capture_output=True, text=True).stdout.strip() or fail(f"No URL for {path} in .gitmodules")
    folder = source / path
    marker = work / f"lib-{platform}.txt"
    wanted = f"{commit} {' '.join(LIBRARIES)}\n"
    if marker.is_file() and marker.read_text(encoding="ascii") == wanted and all((folder / name).is_dir() for name in LIBRARIES):
        print(f"Blender's libraries: {path} at {commit[:10]}, already here", flush=True)
        return folder
    if folder.exists():
        remove_tree(folder)
    folder.mkdir(parents=True)
    _git("init", "-q", cwd=folder)
    _git("remote", "add", "origin", url, cwd=folder)
    _git("lfs", "install", "--local", "--skip-smudge", cwd=folder)
    _git("sparse-checkout", "set", "--no-cone", *[f"/{name}/" for name in LIBRARIES], cwd=folder)
    # Without the blobs of the folders left out, where the server can do that.
    # projects.blender.org has refused some runners now and then (403), and served them
    # on the next run: a few tries, a minute apart.
    for attempt in range(4):
        if attempt:
            print(f"Fetching {path} again in a minute (try {attempt + 1} of 4)", flush=True)
            time.sleep(60)
        if not _git("fetch", "-q", "--depth", "1", "--filter=blob:none", "origin", commit, cwd=folder, check=False):
            break
    else:
        if _git("fetch", "-q", "--depth", "1", "origin", commit, cwd=folder, check=False):
            # What the server said, for a refusal (a 403 from some runners).
            probe = f"{url}/info/refs?service=git-upload-pack"
            try:
                urllib.request.urlopen(urllib.request.Request(probe, headers={"User-Agent": "git/2.47"}), timeout=60)
                print(f"{probe}: answers", flush=True)
            except urllib.error.HTTPError as error:
                print(f"{probe}: {error.code} {error.reason}\n{error.headers}\n{error.read(2000).decode('utf-8', 'replace')}",
                      flush=True)
            except OSError as error:
                print(f"{probe}: {error}", flush=True)
            fail(f"Fetching {path} from {url} failed")
    _git("checkout", "-q", "FETCH_HEAD", cwd=folder)
    _git("lfs", "pull", "--include", ",".join(f"{name}/**" for name in LIBRARIES), cwd=folder)
    for name in LIBRARIES:
        if not (folder / name).is_dir():
            fail(f"{path} at {commit} has no {name}")
    marker.write_text(wanted, encoding="ascii")
    return folder


def _licences(work):
    """The licence files LICENCES names, downloaded and checked; {name: folder}."""
    import hashlib
    folders = {}
    for name, files in LICENCES.items():
        folder = work / "licences" / name
        folder.mkdir(parents=True, exist_ok=True)
        for file_name, url, sha256 in files:
            target = folder / file_name
            if not (target.is_file() and hashlib.sha256(target.read_bytes()).hexdigest() == sha256):
                print(f"Downloading {url}", flush=True)
                try:
                    with urllib.request.urlopen(url, timeout=120) as response:
                        data = response.read()
                except OSError as error:
                    fail(f"Downloading {url} failed: {error}")
                if hashlib.sha256(data).hexdigest() != sha256:
                    fail(f"{url} isn't the file cycles.py names (SHA-256 {hashlib.sha256(data).hexdigest()})")
                target.write_bytes(data)
        folders[f"blender-libs-{name}"] = folder
    return folders


def _python(work, python_root):
    """CMake arguments for the pin's Python, which this runs on."""
    if WINDOWS:
        # Cycles expects Blender's layout there: <root>/313/{include,libs}.
        root = work / "python"
        version = f"{sys.version_info.major}{sys.version_info.minor}"
        for folder in ("include", "libs"):
            if (root / version / folder).exists():
                remove_tree(root / version / folder)
            shutil.copytree(Path(python_root) / folder, root / version / folder)
        return [f"-DPYTHON_ROOT_DIR={root.as_posix()}"]
    library = Path(sysconfig.get_config_var("LIBDIR")) / sysconfig.get_config_var("LDLIBRARY")
    return [f"-DPYTHON_ROOT_DIR={python_root}", f"-DPYTHON_INCLUDE_DIR={sysconfig.get_paths()['include']}",
            f"-DPYTHON_LIBRARY={library.as_posix()}", f"-DPYTHON_LIBPATH={library.parent.as_posix()}"]


def _add_node_writer(source):
    """Adds usdcc's node writer (deps/usd-plugins/cycles/) to Cycles' build as
    src/usdcc_nodes, after src/hydra. The checkout is put back as its commit has it before
    every build (tools/build_usd_plugin.py), so this happens each time."""
    folder = source / "src" / "usdcc_nodes"
    if folder.exists():
        remove_tree(folder)
    shutil.copytree(REPO / "deps" / "usd-plugins" / "cycles", folder)
    lists = source / "src" / "CMakeLists.txt"
    text = lists.read_text(encoding="utf-8")
    if "add_subdirectory(usdcc_nodes)" not in text:
        lists.write_text(text + "\n# usdcc: writes the shader node types (deps/usd-plugins/cycles.py)\n"
                                "add_subdirectory(usdcc_nodes)\n", encoding="utf-8", newline="\n")


def _node_definitions(source, build_dir, usd, libraries, work, resources, env):
    """Runs the node writer and writes cycles_shaders.usda into `resources`."""
    import cycles_shaders
    name = "usdcc_cycles_nodes" + (".exe" if WINDOWS else "")
    # Cycles puts its programs in bin/ (bin/Release with Visual Studio).
    program = next((file for folder in ("bin", "src/usdcc_nodes") for file in sorted((build_dir / folder).rglob(name))
                    if file.is_file()), None) or fail(f"The Cycles build has no {name}")
    # What it loads: OpenUSD's libraries (OpenImageIO, TBB, ...) and Open Image Denoise.
    folders = [str(usd / "lib"), str(usd / "bin"), str(libraries / "openimagedenoise" / ("bin" if WINDOWS else "lib"))]
    run_env = dict(env)
    variable = "PATH" if WINDOWS else "DYLD_FALLBACK_LIBRARY_PATH" if MACOS else "LD_LIBRARY_PATH"
    run_env[variable] = os.pathsep.join(folders + ([run_env[variable]] if run_env.get(variable) else []))
    nodes = work / "cycles_nodes.json"
    print(f"Writing Cycles' shader node types: {program}", flush=True)
    if subprocess.run([str(program), str(nodes)], env=run_env, check=False).returncode != 0:
        fail(f"{program} failed")
    commit = subprocess.run(["git", "rev-parse", "--short=7", "HEAD"], cwd=source,
                            capture_output=True, text=True, check=False).stdout.strip()
    try:
        identifiers, report = cycles_shaders.write(nodes, resources / cycles_shaders.FILE_NAME, commit)
    except ValueError as error:
        fail(str(error))
    if len(identifiers) < 80 or "cycles:principled_bsdf" not in identifiers:
        fail(f"Only {len(identifiers)} Cycles shader nodes in {nodes}")
    print(f"{len(identifiers)} Cycles shader nodes in {resources / cycles_shaders.FILE_NAME}", flush=True)
    if report["ungrouped"]:
        print("Cycles nodes in no group (Other; add them to tools/cycles_shaders.py): " + ", ".join(report["ungrouped"]),
              flush=True)
    if report["skipped"]:
        print("Cycles sockets left out: " + "; ".join(cycles_shaders.summary(report["skipped"])), flush=True)


def _renderer_hints(source):
    """Says what the hints that lay out hdCycles' settings (docs/RENDERER_HINTS.md section 5)
    and this Cycles don't agree on. The pin's "renderer_hints" copies them into the pack."""
    import cycles_renderer_hints
    hints = json.loads(cycles_renderer_hints.HINTS.read_text(encoding="utf-8"))
    try:
        listed = cycles_renderer_hints.keys(cycles_renderer_hints.integrator_source(source))
    except ValueError as error:
        fail(str(error))
    drift = cycles_renderer_hints.drift(hints, listed)
    print(f"Renderer hints checked against {len(listed)} Cycles settings", flush=True)
    if drift["ungrouped"]:
        print("Cycles settings in no group (Other; run tools/cycles_renderer_hints.py, or add them to its BY_HAND): "
              + ", ".join(drift["ungrouped"]), flush=True)
    if drift["unused"]:
        print("Renderer hints that name no Cycles setting: " + ", ".join(drift["unused"]), flush=True)


def build(ctx):
    run, work, usd, source, prefix = ctx.run, ctx.work, ctx.usd, ctx.source, ctx.prefix
    libraries = _libraries(source, work)
    licences = _licences(work)
    # GPL-2.0-or-later, and not used once the patch is in (the docstring says why).
    remove_tree(source / "third_party" / "atomic")
    _add_node_writer(source)

    embree = next((file for pattern in ("embree4.lib", "libembree4.so", "libembree4.dylib")
                   for file in (usd / "lib").glob(pattern)), None) or fail(f"No Embree 4 in {usd / 'lib'}")
    # OpenVDB's headers include Boost's, which Cycles doesn't put on the include path. On
    # Windows OpenUSD has them in include/boost-<version>; Cycles sets CMAKE_CXX_FLAGS
    # itself, so they go to the compiler through MSVC's CL variable. Elsewhere they are
    # in include/, which is on the path already.
    boost = sorted((usd / "include").glob("boost-*"))
    env = dict(os.environ)
    if WINDOWS and boost:
        env["CL"] = f"/I{boost[-1]} " + env.get("CL", "")
    if MACOS:
        # The fmt inside OpenImageIO's headers (10.0) makes a consteval call that Apple
        # clang 21 (Xcode 26) rejects in C++20. Without consteval, fmt checks its format
        # strings at run time instead; nothing else changes.
        env["CXXFLAGS"] = "-DFMT_CONSTEVAL= " + env.get("CXXFLAGS", "")
    if LINUX and shutil.which("g++-14"):
        # Cycles is C++20, and GCC 13 refuses a constructor in OpenUSD's
        # retainedDataSource.h there, which GCC 14 only warns about.
        env.update(CC=shutil.which("gcc-14"), CXX=shutil.which("g++-14"))
    build_dir, install = work / "build", work / "install"
    command = ["cmake", "-S", source, "-B", build_dir]
    command += ["-G", VS_GENERATOR, "-A", VS_ARCH] if WINDOWS else ["-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release"]
    command += [
        f"-DPXR_ROOT={usd.as_posix()}",
        f"-DCMAKE_INSTALL_PREFIX={install.as_posix()}",
        f"-DOPENEXR_ROOT_DIR={usd.as_posix()}", f"-DIMATH_ROOT_DIR={usd.as_posix()}",
        f"-DEMBREE_ROOT_DIR={usd.as_posix()}", f"-DEMBREE_INCLUDE_DIR={(usd / 'include').as_posix()}",
        f"-DEMBREE_EMBREE4_LIBRARY={embree.as_posix()}",
        "-DWITH_CYCLES_EMBREE=ON", "-DWITH_CYCLES_HYDRA_RENDER_DELEGATE=ON", "-DWITH_CYCLES_USD=OFF",
        "-DWITH_CYCLES_STANDALONE=OFF", "-DWITH_CYCLES_STANDALONE_GUI=OFF",
        "-DWITH_CYCLES_DEVICE_CUDA=OFF", "-DWITH_CYCLES_DEVICE_OPTIX=OFF", "-DWITH_CYCLES_DEVICE_HIP=OFF",
        "-DWITH_CYCLES_DEVICE_HIPRT=OFF", "-DWITH_CYCLES_DEVICE_ONEAPI=OFF",
        f"-DWITH_CYCLES_DEVICE_METAL={'ON' if MACOS else 'OFF'}",
        "-DWITH_CYCLES_OSL=OFF", "-DWITH_CYCLES_ALEMBIC=OFF", "-DWITH_CYCLES_OPENIMAGEDENOISE=ON",
        *_python(work, ctx.python_root),
    ]
    if MACOS:
        command += ["-DCMAKE_OSX_ARCHITECTURES=arm64"]
    print("Configuring Cycles:", " ".join(str(part) for part in command), flush=True)
    run(command, env=env)
    run(["cmake", "--build", build_dir, "--config", "Release", "--parallel", str(ctx.jobs or os.cpu_count() or 4)], env=env)
    if install.exists():
        remove_tree(install)
    run(["cmake", "--install", build_dir, "--config", "Release"])

    # The delegate, where OpenUSD's plugin/usd/plugInfo.json finds it (*/resources/).
    extension = ".dll" if WINDOWS else ".dylib" if MACOS else ".so"
    library = next((file for file in (install / "hydra").glob(f"*hdCycles{extension}")), None) \
        or fail(f"Cycles' install has no hdCycles{extension} in {install / 'hydra'}")
    resources = install / "hydra" / "hdCycles" / "resources"
    if not (resources / "plugInfo.json").is_file():
        fail(f"Cycles' install has no {resources / 'plugInfo.json'}")
    kernels = install / "source"
    if MACOS and not (kernels / "kernel" / "device" / "metal" / "kernel.metal").is_file():
        fail(f"Cycles' install has no Metal kernel source in {kernels}")
    plugins = prefix / "plugin" / "usd"
    plugins.mkdir(parents=True, exist_ok=True)
    copy_file(library, plugins)
    shutil.copytree(resources, plugins / "hdCycles" / "resources")
    # Cycles finds its data from the plugin's resource path (path_init() in hydra/plugin.cpp).
    # Upstream's plugInfo.json points it two folders up, at the root of Cycles' own
    # install, where source/ is; in a pack that would be plugin/. Here it's the
    # delegate's resources folder, which has everything Cycles reads.
    info_file = plugins / "hdCycles" / "resources" / "plugInfo.json"
    info = json.loads(info_file.read_text(encoding="utf-8"))
    for plugin in info["Plugins"]:
        plugin["ResourcePath"] = "resources"
    info_file.write_text(json.dumps(info, indent=4) + "\n", encoding="utf-8", newline="\n")
    if MACOS:
        shutil.copytree(kernels, plugins / "hdCycles" / "resources" / "source")
    _node_definitions(source, build_dir, usd, libraries, work, plugins / "hdCycles" / "resources", env)
    _renderer_hints(source)

    # Open Image Denoise: on Windows in bin/, beside the DLLs it's found with; elsewhere in
    # a folder of the delegate's, as MoonRay keeps its libraries under plugin/usd/moonray.
    oidn = libraries / "openimagedenoise" / ("bin" if WINDOWS else "lib")
    target = prefix / "bin" if WINDOWS else plugins / "hdCycles" / "lib"
    taken = []
    for file in sorted(oidn.iterdir()):
        stem = file.name.split(".")[0]
        if stem.startswith("lib"):
            stem = stem[3:]
        if stem in OIDN_PARTS and (file.suffix == ".dll" if WINDOWS else ".so" in file.name or ".dylib" in file.name):
            target.mkdir(parents=True, exist_ok=True)
            if file.is_symlink():
                os.symlink(os.readlink(file), target / file.name)
            else:
                copy_file(file, target)
            taken.append(file.name)
    if not any(name.split(".")[0].removeprefix("lib") == "OpenImageDenoise_device_cpu" for name in taken):
        fail(f"No Open Image Denoise CPU device in {oidn}")
    print(f"Open Image Denoise: {', '.join(taken)}", flush=True)

    # Cycles' own notices of the code it adapted (src/doc/license), with its LICENSE,
    # which tools/build_usd_plugin.py takes from the top of the checkout.
    notices = prefix / "licenses" / "usd-plugins" / "cycles" / "cycles-notices"
    shutil.copytree(source / "src" / "doc" / "license", notices, ignore=shutil.ignore_patterns("CMakeLists.txt"))

    if LINUX:
        # The delegate finds OpenUSD's libraries in lib/ and Open Image Denoise in
        # hdCycles/lib; Open Image Denoise finds its modules beside itself and TBB in lib/.
        from _elf import elf_files, set_runpath
        set_runpath(plugins / library.name, ["$ORIGIN/../../lib", "$ORIGIN/hdCycles/lib"])
        for file in elf_files(target):
            if file.name.split(".")[0].removeprefix("lib") in OIDN_PARTS:
                set_runpath(file, ["$ORIGIN", "$ORIGIN/../../../../lib"])
    if MACOS:
        # The delegate finds Open Image Denoise in hdCycles/lib. tools/build_usd_plugin.py
        # then keeps that relative rpath and adds the ones to lib/ (OpenUSD's, and TBB
        # for Open Image Denoise's CPU device).
        from _macho import edit, rpaths
        delegate = plugins / library.name
        edit(delegate, new_rpaths=[*rpaths(delegate), "@loader_path/hdCycles/lib"])
    return licences
