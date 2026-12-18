"""Configures and builds usdcc.

Bootstraps the vcpkg submodule if needed, then runs CMake configure and build.
Mirrors the manual steps documented in docs/BUILDING.md.

    python tools/build.py
    python tools/build.py --configuration Debug --run
    python tools/build.py --usd-install C:\\usd\\install
    python tools/build.py --run --scene test_data/cube_and_sphere.usda
    python tools/build.py --without-tests
    python tools/build.py --without viewport_broadcast --without s3
    python tools/build.py --without all
    python tools/build.py --warnings-as-errors

On Windows it builds with Visual Studio. On Linux and macOS it uses Ninja when
there is one on PATH (else CMake's default generator) and vcpkg's dynamic
triplet. Linux is built and tested in WSL 2 (docs/LINUX_WSL.md, tools/wsl.py),
macOS on Apple Silicon (docs/MACOS.md).

Standard library only. `python tools/build.py --help` lists the options.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from _common import (  # noqa: E402
    CONFIGURATIONS, EXE_SUFFIX, MACOS, REPO, SHIPPED_PLUGINS, VCPKG_BOOTSTRAP, VCPKG_EXE, VCPKG_TRIPLET, VS_ARCH, VS_GENERATOR, WINDOWS,
    cache_on, cache_value, copy_tree, fail, multi_config_build, multi_config_generator, remove_tree, run)

BUILD_DIR = REPO / "build"
VCPKG_DIR = REPO / "external/vcpkg"
# The features on by default that --without can leave out, as the top-level CMakeLists.txt
# declares them with usdcc_feature() (docs/BUILD_OPTIONS.md). RTX Render, off by
# default, has --with-rtx and --without-rtx.
OPTIONAL_FEATURES = ["VIEWPORT_BROADCAST", "UV_VIEW", "HTTP", "WEBDAV", "S3", "ASSETSERVER", "FBX", "PHYSICS_JOLT", "VRAY_RENDER",
                     "BLENDER_MESH_TOOLS", "UPDATES", "PACKS", "EDITOR_LINK"]


def parser(description=None):
    result = argparse.ArgumentParser(description=description or __doc__.split("\n\n")[0])
    result.add_argument("--configuration", choices=CONFIGURATIONS, default="RelWithDebInfo",
                        help="CMake build configuration (default: RelWithDebInfo)")
    result.add_argument("--generator", help=f'CMake generator (default on Windows: "{VS_GENERATOR}")')
    result.add_argument("--arch", default=VS_ARCH, help=f"target architecture, for Visual Studio's -A (default: {VS_ARCH}, this machine's)")
    result.add_argument("--usd-install", metavar="DIR",
                        help="an OpenUSD install (holding pxrConfig.cmake); the build remembers it")
    result.add_argument("--usdcc-version", default="", metavar="VERSION",
                        help="the release's version (0.2.0, 0.2.0-beta.1), for a release build; release.yml "
                             "passes the release's tag without its v. Without it, it's a development build, "
                             "named after the last release tag (docs/RELEASE.md)")
    result.add_argument("--scene", metavar="FILE", help="a USD stage to open on launch; only with --run")
    result.add_argument("--with-rtx", action="store_true",
                        help="enable native RTX; give matching --ovrtx-root/--ovstage-root package roots and a "
                             "CUDA toolkit. Later builds keep these CMake cache values")
    result.add_argument("--without-rtx", action="store_true",
                        help="disable native RTX and GPU tests (what a fresh build does)")
    result.add_argument("--ovrtx-root", metavar="DIR")
    result.add_argument("--ovstage-root", metavar="DIR")
    result.add_argument("--rtx-gpu-tests", action="store_true",
                        help="enable labeled GPU tests; build rtx_gpu_test_bins before running CTest")
    result.add_argument("--without", action="append", default=[], metavar="FEATURE",
                        help="leave a feature out of the build, repeatable: "
                             + ", ".join(name.lower() for name in OPTIONAL_FEATURES) + ", or all"
                             + " (docs/BUILD_OPTIONS.md). The next build without it has the feature again")
    result.add_argument("--without-tests", action="store_true",
                        help="skip the usdcc_tests executable and CTest registration; the next build "
                             "without this option builds them again")
    result.add_argument("--sanitize", nargs="?", const="address,undefined", default="", metavar="LIST",
                        help="build with sanitizers, for running the tests: address,undefined unless a list "
                             "is given (docs/STABILITY.md). GCC or Clang only. The next build without this "
                             "option is a normal one again; both rebuild everything")
    result.add_argument("--warnings-as-errors", action="store_true",
                        help="a compiler warning in usdcc's own code fails the build, as in CI "
                             "(docs/BUILD_OPTIONS.md §13). The next build without this option is "
                             "without it again")
    result.add_argument("--compiler-launcher", metavar="PROGRAM",
                        help="run each compile of usdcc's own code through this, such as ccache (vcpkg's "
                             "packages build without it). Later builds keep it; an empty value removes it")
    result.add_argument("--clean", action="store_true", help="remove the build directory before configuring")
    result.add_argument("--run", action="store_true", help="launch usdcc after a successful build")
    # Visual Studio compiles each project's files in parallel by itself, so few projects at
    # a time is enough. Ninja's jobs are compilers: all the cores.
    result.add_argument("--jobs", type=int, default=min(os.cpu_count() or 2, 4) if not MACOS else (os.cpu_count() or 2),
                        help="maximum parallel build jobs (default: up to 4; on macOS the core count)")
    return result


def executable(configuration):
    """Where the build puts usdcc."""
    folder = BUILD_DIR / "src/cpp/app"
    if multi_config_build(BUILD_DIR):
        folder = folder / configuration
    if MACOS:
        return folder / "usdcc.app/Contents/MacOS/usdcc"
    return folder / f"usdcc{EXE_SUFFIX}"


def shipped_plugins_folder():
    """build/shipped_plugins, holding the Python plugins a deploy ships (SHIPPED_PLUGINS),
    so the app run from the build loads them as a deployed one does. Each is a link to
    its folder in src/plugins, so editing it there and reloading it in the app works;
    a copy where links aren't allowed (Windows without Developer Mode). A plugin of a
    feature this build was configured without is left out, as a deploy leaves it out."""
    folder = BUILD_DIR / "shipped_plugins"
    if folder.exists():
        remove_tree(folder)  # unlinks the links, leaving src/plugins alone
    folder.mkdir(parents=True)
    features = BUILD_DIR / "features.json"
    left_out = set()
    if features.is_file():
        left_out = {name for feature in json.loads(features.read_text(encoding="utf-8"))["features"]
                    if not feature["included"] for name in feature["folders"]}
    for plugin in SHIPPED_PLUGINS:
        if plugin in left_out:
            continue
        source = REPO / "src/plugins" / plugin
        try:
            os.symlink(source, folder / plugin, target_is_directory=True)
        except OSError:
            copy_tree(source, folder / plugin, exclude_dirs=["__pycache__"])
    return folder


def launch(exe, usd_install, scene):
    # USD_INSTALL is a CMake cache variable: once configured, it sticks around
    # across future builds without needing --usd-install again. But the
    # environment below only has the value when the caller passes it, so read it
    # back from the cache as a fallback — otherwise a later `tools/run.py` with
    # no arguments launches without USD's libraries on the path and fails with
    # "usd_usdImagingGL.dll was not found" even though the build itself succeeds.
    usd_install = usd_install or cache_value(BUILD_DIR, "USD_INSTALL")

    environment = dict(os.environ)
    if usd_install:
        # USD's libraries (split across bin/ and lib/ on Windows) and Hydra
        # render-delegate plugins (e.g. hdEmbree) aren't copied next to usdcc;
        # point the launched process at the USD install instead.
        # On macOS only at the plugins: the rpaths reach the libraries, and
        # DYLD_LIBRARY_PATH would replace the system's own by name (docs/MACOS.md).
        if WINDOWS:
            folders = [os.path.join(usd_install, "bin"), os.path.join(usd_install, "lib")]
            variable = "PATH"
        else:
            folders = [os.path.join(usd_install, "lib")]
            variable = "LD_LIBRARY_PATH"
        if not MACOS:
            environment[variable] = os.pathsep.join(folders + [environment.get(variable, "")]).rstrip(os.pathsep)
        environment["PXR_PLUGINPATH_NAME"] = os.path.join(usd_install, "plugin", "usd")

    arguments = ["--plugin-path", str(shipped_plugins_folder())]
    if cache_on(BUILD_DIR, "USDCC_BUILD_RTX_RENDER"):
        arguments += ["--plugin-path", str(BUILD_DIR / "plugins")]
    if scene:
        # Against the caller's folder, whatever the app's own turns out to be: a
        # scene it can't find leaves the app looking as if nothing was asked for.
        scene = Path(scene).resolve()
        if not scene.exists():
            fail(f"No such scene: {scene}")
        arguments.append(str(scene))

    # This is the user's interactive app: leave it running on its own.
    detached = ({"creationflags": subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP} if WINDOWS
                else {"start_new_session": True})
    subprocess.Popen([str(exe)] + arguments, env=environment, stdin=subprocess.DEVNULL,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **detached)


def main(argv=None, description=None):
    args = parser(description).parse_args(argv)
    if args.jobs < 1:
        fail("--jobs must be positive")
    rtx_options = args.with_rtx or args.ovrtx_root or args.ovstage_root or args.rtx_gpu_tests
    if args.without_rtx and rtx_options:
        fail("--without-rtx cannot be combined with native RTX options.")
    if args.without_tests and args.rtx_gpu_tests:
        fail("--without-tests cannot be combined with --rtx-gpu-tests.")

    # --- vcpkg submodule ------------------------------------------------------

    bootstrap = VCPKG_DIR / VCPKG_BOOTSTRAP
    if not bootstrap.is_file():
        # Not --recursive: none of ours needs its own submodules, and the Hydra Viewport
        # Toolbox's is a second vcpkg we don't use (docs/HYDRA_VIEWPORT_TOOLBOX.md).
        print("vcpkg submodule not initialized, running git submodule update --init...")
        run(["git", "-C", REPO, "submodule", "update", "--init"])
    if not (VCPKG_DIR / VCPKG_EXE).is_file():
        print("Bootstrapping vcpkg...")
        # The bootstrap downloads vcpkg from GitHub's releases, which fail now and then for
        # a moment (a 5xx, or "618 jwt:expired"): tried again, with a pause, before giving up.
        command = [str(part) for part in ([] if WINDOWS else ["sh"]) + [bootstrap, "-disableMetrics"]]
        for pause in (5, 15, 30):
            sys.stdout.flush()
            if subprocess.run(command, check=False).returncode == 0 or (VCPKG_DIR / VCPKG_EXE).is_file():
                break
            print(f"Bootstrapping vcpkg failed; trying again in {pause} s", flush=True)
            time.sleep(pause)
        else:
            run(command)

    # --- configure ------------------------------------------------------------

    if args.clean and BUILD_DIR.exists():
        print(f"Removing existing build directory: {BUILD_DIR}")
        remove_tree(BUILD_DIR)

    generator = args.generator
    if not generator:
        if WINDOWS:
            generator = VS_GENERATOR
        else:
            # The one the build folder already has, so a second run doesn't clash.
            generator = cache_value(BUILD_DIR, "CMAKE_GENERATOR") or ("Ninja" if shutil.which("ninja") else None)

    # Features to leave out (docs/BUILD_OPTIONS.md): USDCC_BUILD_<NAME>=OFF each. Every
    # run says so for each feature named or not, so a build without --without has them again.
    without = {name.upper().replace("-", "_") for name in args.without}
    if "ALL" in without:
        without = without - {"ALL"} | set(OPTIONAL_FEATURES)
    unknown = sorted(without - set(OPTIONAL_FEATURES))
    if unknown:
        fail(f"--without: no feature {', '.join(unknown)}; there are {', '.join(OPTIONAL_FEATURES)}.")
    # Mesh tools are in every build unless left out. Dependency downloads happen here,
    # never implicitly during a direct CMake configure.
    if "BLENDER_MESH_TOOLS" not in without:
        run([sys.executable, REPO / "tools/build_blender_mesh.py", "--fetch", "--jobs", str(args.jobs)])
    configure = ["cmake", "-S", REPO, "-B", BUILD_DIR]
    configure += [f"-DUSDCC_BUILD_{name}={'OFF' if name in without else 'ON'}" for name in OPTIONAL_FEATURES]
    if generator:
        configure += ["-G", generator]
    if generator and generator.startswith("Visual Studio"):
        configure += ["-A", args.arch]
    if not multi_config_generator(generator):
        configure.append(f"-DCMAKE_BUILD_TYPE={args.configuration}")
    if not WINDOWS:
        configure.append(f"-DVCPKG_TARGET_TRIPLET={VCPKG_TRIPLET}")
    if args.usd_install:
        configure.append(f"-DUSD_INSTALL={args.usd_install}")
    # Always, so a release build's version doesn't stay in the CMake cache for
    # the development builds after it.
    configure.append(f"-DUSDCC_VERSION={args.usdcc_version}")
    # Every time, not only when skipping them: the CMake cache keeps the value,
    # and a build without --without-tests should have its tests again.
    configure.append(f"-DUSDCC_BUILD_TESTS={'OFF' if args.without_tests else 'ON'}")
    # Every time too: a build without --sanitize is a normal one again.
    configure.append(f"-DUSDCC_SANITIZE={args.sanitize.replace(',', ';')}")
    configure.append(f"-DUSDCC_WARNINGS_AS_ERRORS={'ON' if args.warnings_as_errors else 'OFF'}")
    # A -D, not CMake's environment variable of the same name, which vcpkg's port builds
    # would inherit on Linux and macOS.
    if args.compiler_launcher is not None:
        configure += [f"-DCMAKE_{language}_COMPILER_LAUNCHER={args.compiler_launcher}" for language in ("C", "CXX")]
    if rtx_options:
        configure.append("-DUSDCC_BUILD_RTX_RENDER=ON")
    if args.without_rtx:
        configure += ["-DUSDCC_BUILD_RTX_RENDER=OFF", "-DUSDCC_RTX_GPU_TESTS=OFF"]
    if args.ovrtx_root:
        configure.append(f"-DUSDCC_RTX_OVRTX_ROOT={args.ovrtx_root}")
    if args.ovstage_root:
        configure.append(f"-DUSDCC_RTX_OVSTAGE_ROOT={args.ovstage_root}")
    if args.rtx_gpu_tests:
        configure.append("-DUSDCC_RTX_GPU_TESTS=ON")

    print(f"Configuring ({generator or 'default generator'})...")
    run(configure)

    # --- build ----------------------------------------------------------------

    print(f"Building ({args.configuration})...")
    # --parallel: several projects at a time (each compiles its files in
    # parallel too, within one shared limit; see the top-level CMakeLists.txt).
    run(["cmake", "--build", BUILD_DIR, "--config", args.configuration, "--parallel", str(args.jobs)])

    exe = executable(args.configuration)
    print(f"Build succeeded: {exe}")

    if args.run:
        print("Launching usdcc...")
        launch(exe, args.usd_install, args.scene)


if __name__ == "__main__":
    main()
