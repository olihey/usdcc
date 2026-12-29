#!/usr/bin/env python3
"""Updates usdcc, usdcc-render and usdcc-line-render, builds them, and deploys a usdcc with
every pack, to try changes in all three together without a release.

It works in a folder of its own, a workspace, with clones that nobody works in: an update
switches their branches. Make one, then run the script that is in it:

    python3 tools/build_deploy.py --init ~/usdcc_deploy
    cd ~/usdcc_deploy

    ./build_deploy.py                 update to the latest main, build what changed, deploy
    ./build_deploy.py --run           ... and start it
    ./build_deploy.py --no-update     build what is checked out there, uncommitted changes too
    ./build_deploy.py --branch usdcc-render=feat/x --branch usdcc=fix/y
                                      those branches from GitHub, the latest main of the rest

On Windows it is build_deploy.cmd that starts it there:

    python tools\\build_deploy.py --init C:\\usdcc_deploy
    cd C:\\usdcc_deploy
    .\\build_deploy --run
    .\\build_deploy --ovrtx-root C:\\sdk\\ovrtx --ovstage-root C:\\sdk\\ovstage
                                      with RTX Render, from then on (docs/done/RTX_RENDER.md)

The workspace:

    build_deploy.py       a link to usdcc/tools/build_deploy.py; on Windows build_deploy.cmd,
                          which starts it
    usdcc/, usdcc-render/, usdcc-line-render/
    deps/                 OpenUSD and the packs that aren't built here, prebuilt, as usdcc pins
                          them. PySide6 is in usdcc/external/pyside-install
    build/                the packs' builds, and logs/. usdcc's own is in usdcc/build
    deploy/usdcc.app      to start from the Finder; on Windows the folder deploy/usdcc
    deploy/usdcc          the same from a terminal, with a scene if one is given; on Windows
                          deploy/usdcc.cmd, which is what to start there
    deploy/packs/         the packs

The deploy has a settings profile of its own (USDCC_TEST_PROFILE=deploy, in ~/.qttest, on Windows
in %LOCALAPPDATA%\\qttest), so an installed usdcc, its settings and its packs are never touched. The
first one copies the user's usdcc.ini into it, for the Arnold and RenderMan folders. On Windows
usdcc.cmd sets the profile: usdcc\\bin\\usdcc.exe started by itself uses the user's own.

A Windows deploy also has the Blender mesh tools and, once told where NVIDIA's packages are, RTX
Render. No release has the two together, as one is GPL and the other loads a proprietary runtime:
such a deploy is for the machine it was made on (docs/RELEASE.md section 6).

macOS on Apple Silicon, and Windows. Needs git, CMake and uv, which has the Python that OpenUSD
was built with; on macOS also Ninja and Xcode, on Windows Visual Studio 2022, and a CUDA 12 toolkit
for RTX Render. Standard library only.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import plistlib
import re
import shutil
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

sys.path[:0] = [str(Path(__file__).resolve().parent), str(Path(__file__).resolve().parent / "ci")]
from _common import ASSET_PLATFORM, REPO, WINDOWS, copy_tree, fail, remove_tree  # noqa: E402

# The workspace, when this script is in one.
ROOT = REPO.parent
MARKER = ".usdcc-workspace"
SCRIPT = "tools/build_deploy.py"
USDCC = ROOT / "usdcc"
OWN_PACKS = ("usdcc-render", "usdcc-line-render")
REPOS = {"usdcc": "master", "usdcc-render": "main", "usdcc-line-render": "main"}
GITHUB = "https://github.com/olihey"

BUILD, DEPS, DEPLOY = ROOT / "build", ROOT / "deps", ROOT / "deploy"
LOGS, STATE = BUILD / "logs", BUILD / "state.json"
APP, PACKS = DEPLOY / ("usdcc" if WINDOWS else "usdcc.app"), DEPLOY / "packs"
LAUNCHER = DEPLOY / ("usdcc.cmd" if WINDOWS else "usdcc")
# As usdcc names the platform (PackStore::platformName()).
PACK_PLATFORM = {"win64": "windows-x64", "win-arm64": "windows-arm64"}.get(ASSET_PLATFORM, ASSET_PLATFORM)

PROFILE = "deploy"
# Where Qt's test mode, which USDCC_TEST_PROFILE turns on, puts the profile.
LOCAL_DATA = Path(os.environ.get("LOCALAPPDATA") or Path.home() / "AppData/Local")
QT_TEST = LOCAL_DATA / "qttest" if WINDOWS else Path.home() / ".qttest/Library"
# The app's, which has the packs for both, and usdcc_node's.
APP_PROFILE, NODE_PROFILE = f"usdcc-test-{PROFILE}", f"usdcc-node-test-{PROFILE}"

# NVIDIA's packages for RTX Render, from their GitHub releases (deps/rtx-native.json): usdcc
# downloads neither, so a run is told where they are.
RTX_PACKAGES = ("ovrtx", "ovstage")


def say(message):
    print(f"\033[1m==> {message}\033[0m" if sys.stdout.isatty() and not WINDOWS else f"==> {message}", flush=True)


def git(repo, *arguments, check=True):
    result = subprocess.run(["git", "-C", str(ROOT / repo), *arguments], capture_output=True, encoding="utf-8", errors="replace")
    if check and result.returncode:
        fail(f"{repo}: git {' '.join(arguments)} failed:\n{result.stderr.strip()}")
    return result.stdout.strip()


# --- the workspace ----------------------------------------------------------------------------

def make_workspace(folder):
    """Makes `folder` a workspace, with usdcc in it: the rest comes with the first update."""
    if folder.exists() and (not folder.is_dir() or any(folder.iterdir())):
        fail(f"{folder} isn't an empty folder")
    folder.mkdir(parents=True, exist_ok=True)
    (folder / MARKER).write_text("A workspace of usdcc's tools/build_deploy.py, which switches the branches of the clones in it.\n")
    # On Windows a symbolic link needs Developer Mode or an administrator. Any Python will do to
    # start with, and uv has one.
    if WINDOWS:
        start = folder / "build_deploy.cmd"
        script = SCRIPT.replace("/", "\\")
        start.write_text(f'@uv run --no-project python -B "%~dp0usdcc\\{script}" %*\n', encoding="ascii")
    else:
        start = folder / "build_deploy.py"
        start.symlink_to(f"usdcc/{SCRIPT}")
    subprocess.run(["git", "clone", f"{GITHUB}/usdcc.git", str(folder / "usdcc")], check=True)
    say(f"{folder} is ready: run {start.name} there")


def check_workspace():
    """Stops outside a workspace: beside a clone somebody works in there are others like it."""
    if not (ROOT / MARKER).is_file() or REPO != USDCC:
        fail(f"{REPO} isn't in a workspace, whose clones this may switch to other branches. "
             f"Make one with --init FOLDER, and run the build_deploy in it.")


# --- the checkouts ----------------------------------------------------------------------------

def has(repo, thing):
    """Whether git knows `thing` in the repository: a branch, or a file as BRANCH:PATH."""
    return subprocess.run(["git", "-C", str(ROOT / repo), "cat-file", "-e", thing], capture_output=True).returncode == 0


def update(branches):
    say("Updating the checkouts")
    for repo in REPOS:
        if not (ROOT / repo / ".git").exists():
            subprocess.run(["git", "clone", f"{GITHUB}/{repo}.git", str(ROOT / repo)], check=True)
    fetches = {repo: subprocess.Popen(["git", "-C", str(ROOT / repo), "fetch", "--quiet", "--tags", "--prune", "origin"])
               for repo in REPOS}
    failed = [repo for repo, process in fetches.items() if process.wait()]
    if failed:
        fail(f"git fetch failed for {', '.join(failed)}; --no-update builds what is here")
    # All of it first: nothing is switched when one can't be.
    for repo in REPOS:
        if git(repo, "status", "--porcelain", "--untracked-files=no", "--ignore-submodules=all"):
            fail(f"{repo} has uncommitted changes. Commit or stash them, or build them as they are with --no-update.")
        branch = f"origin/{branches.get(repo, REPOS[repo])}"
        if not has(repo, branch):
            fail(f"{repo} has no {branch}. Is the branch pushed?")
        if repo == "usdcc" and not has(repo, f"{branch}:{SCRIPT}"):
            fail(f"usdcc's {branch} has no {SCRIPT}, so this couldn't go on from it: merge master into it.")
    for repo, main_branch in REPOS.items():
        if repo in branches:
            git(repo, "checkout", "--quiet", "--detach", f"origin/{branches[repo]}")
        else:
            git(repo, "checkout", "--quiet", main_branch)
            git(repo, "merge", "--quiet", "--ff-only", f"origin/{main_branch}")
    # Not --recursive: the Hydra Viewport Toolbox's own submodule is a second vcpkg nothing uses.
    git("usdcc", "submodule", "update", "--init")


def show_checkouts():
    for repo in REPOS:
        branch = git(repo, "branch", "--show-current") or "detached"
        dirty = " + uncommitted changes" if git(repo, "status", "--porcelain", "--untracked-files=no") else ""
        print(f"    {repo:18} {git(repo, 'log', '-1', '--format=%h %s')}  [{branch}]{dirty}", flush=True)


def source_key(repo):
    """The commit, and a hash of what isn't committed."""
    changes = git(repo, "diff", "HEAD") + git(repo, "status", "--porcelain")
    return git(repo, "rev-parse", "HEAD") + (f"+{hashlib.sha256(changes.encode()).hexdigest()[:12]}" if changes else "")


# --- the Python the pins name -----------------------------------------------------------------

def restart():
    """Goes on in the Python that OpenUSD was built with, which usdcc's tools need, and with
    this script as the update left it."""
    wanted = json.loads((USDCC / "deps/usd.json").read_text(encoding="utf-8-sig"))["python"]
    if not shutil.which("uv"):
        fail(f"uv isn't installed: {'winget install astral-sh.uv' if WINDOWS else 'brew install uv'}")
    find = ["uv", "python", "find", "--no-project", "--managed-python", wanted]
    found = subprocess.run(find, capture_output=True, text=True)
    if found.returncode:
        subprocess.run(["uv", "python", "install", wanted], check=True)
        found = subprocess.run(find, capture_output=True, text=True, check=True)
    python = found.stdout.strip()
    command = [python, "-B", str(USDCC / SCRIPT), "--updated", *sys.argv[1:]]
    if not WINDOWS:
        os.execv(python, command)
    # There execv() gives the prompt back while the new process goes on.
    process = subprocess.Popen(command)
    while True:
        try:
            sys.exit(process.wait())
        except KeyboardInterrupt:
            pass  # it gets the Ctrl+C too, and ends by itself


# --- what is downloaded -----------------------------------------------------------------------

def fetch_dependencies():
    """OpenUSD with the packs that aren't built here, and PySide6. Returns OpenUSD's folder."""
    import fetch_usd
    import pyside_asset
    import usd_asset
    say("OpenUSD, PySide6 and the prebuilt packs")
    # A folder per OpenUSD: a new pin gets a new one.
    usd = DEPS / usd_asset.describe(USDCC / "deps/usd.json")["name"]
    every_pack = fetch_usd.standard_packs
    fetch_usd.standard_packs = lambda optional=False: [pack for pack in every_pack(optional) if pack not in OWN_PACKS]
    usd.mkdir(parents=True, exist_ok=True)
    fetch_usd.main([str(usd), "--optional"])

    asset = pyside_asset.describe()
    folder, marker = USDCC / "external/pyside-install", USDCC / "external/pyside-install/.asset"
    if not marker.is_file() or marker.read_text().strip() != asset["name"]:
        print(f"PySide6: {asset['name']}", flush=True)
        archive = BUILD / asset["zip"]
        urllib.request.urlretrieve(f"{GITHUB}/usdcc/releases/download/{asset['tag']}/{asset['zip']}", archive)
        if folder.exists():
            remove_tree(folder)
        fetch_usd.unzip(archive, USDCC / "external")
        marker.write_text(asset["name"] + "\n")
        archive.unlink()
    return usd


# --- the builds -------------------------------------------------------------------------------

def build_own_pack(pack, usd, jobs):
    """Builds usdcc-render or usdcc-line-render at the checkout's commit, by usdcc's pin of it with
    only the commit replaced: what the release of a new pin would build. Runs in a process of its own."""
    import build_usd_plugin
    import usd_plugin_asset
    load = usd_plugin_asset.load

    def load_here(name):
        spec = load(name)
        if name == pack:
            spec["repository"] = str(ROOT / pack)
            spec["commit"] = git(pack, "rev-parse", "HEAD")
            spec["version"] = git(pack, "describe", "--tags", "--always")
        return spec

    usd_plugin_asset.load = load_here
    work = BUILD / pack
    build_usd_plugin.main([pack, "--usd-install", str(usd), "--work", str(work), "--jobs", str(jobs)])


def own_pack_key(pack, usd):
    """What a build of the pack depends on: its commit, OpenUSD, and usdcc's build of it."""
    digest = hashlib.sha256()
    pins = USDCC / "deps/usd-plugins"
    for file in (pins / f"{pack}.json", pins / f"{pack}.py", USDCC / "tools/build_usd_plugin.py"):
        if file.is_file():
            digest.update(file.read_bytes())
    return f"{git(pack, 'rev-parse', 'HEAD')} {usd.name} {digest.hexdigest()[:12]}"


def rtx_packages(state, args):
    """The folders of NVIDIA's packages for RTX Render, as this run or an earlier one was given
    them; empty for a deploy without it."""
    given = {name: getattr(args, f"{name}_root") for name in RTX_PACKAGES}
    if args.without_rtx:
        state["rtx"] = {}
    elif any(given.values()):
        if ASSET_PLATFORM != "win64":
            fail("RTX Render is for Windows on x64 only.")
        if not all(given.values()):
            fail("RTX Render needs both packages: --ovrtx-root and --ovstage-root.")
        state["rtx"] = {name: str(folder.expanduser().resolve()) for name, folder in given.items()}
    if not state["rtx"]:
        if ASSET_PLATFORM == "win64":
            print("    without RTX Render: --ovrtx-root and --ovstage-root name NVIDIA's packages for it, once")
        return {}
    pins = json.loads((USDCC / "deps/rtx-native.json").read_text(encoding="utf-8-sig"))
    for name, folder in state["rtx"].items():
        info = Path(folder) / f"{name}-build-info.json"
        found = json.loads(info.read_text(encoding="utf-8-sig")).get("build_string", "") if info.is_file() else "none"
        if found.lower() != pins[name]["build"].lower():
            fail(f"usdcc pins {name} {pins[name]['build']}, and {folder} has {found}. Pass the folder of the pinned one "
                 f"with --{name}-root, or --without-rtx.")
    return state["rtx"]


def build_all(usd, state, args, rtx):
    """usdcc and the packs built here, at the same time; returns the packs' new keys."""
    keys = {pack: own_pack_key(pack, usd) for pack in OWN_PACKS}
    myself = [sys.executable, "-B", str(Path(__file__).resolve())]
    commands = {}
    for pack in OWN_PACKS:
        if args.force or state["built"].get(pack) != keys[pack] or not (BUILD / pack / "pack/usd-plugins" / f"{pack}.json").is_file():
            commands[pack] = [*myself, "--build-pack", pack, "--usd", str(usd), "--jobs", str(args.jobs or os.cpu_count() or 4)]
        if git(pack, "status", "--porcelain", "--untracked-files=no"):
            print(f"warning: {pack} has uncommitted changes, which are NOT built: commit them first (no push needed)")
    commands["usdcc"] = [sys.executable, "-B", str(USDCC / "tools/build.py"), "--usd-install", str(usd), "--without-tests"]
    if args.jobs or not WINDOWS:  # there these are projects, which share the cores: build.py's own default
        commands["usdcc"] += ["--jobs", str(args.jobs or os.cpu_count() or 4)]
    if rtx:
        commands["usdcc"] += ["--with-rtx", "--ovrtx-root", rtx["ovrtx"], "--ovstage-root", rtx["ovstage"]]
    else:
        commands["usdcc"].append("--without-rtx")
    if not WINDOWS:  # no macOS deploy has them
        commands["usdcc"] += ["--without", "blender_mesh_tools"]
    if state["usd"] not in (None, usd.name):
        commands["usdcc"].append("--clean")
    run_logged(commands)
    state["built"].update(keys)
    state["usd"] = usd.name
    return keys


def run_logged(commands):
    """Runs the commands at the same time, each with a log; ends with the log's tail if one fails."""
    LOGS.mkdir(parents=True, exist_ok=True)
    # The machine stays usable meanwhile. What these start is of the same class.
    options = {"creationflags": subprocess.BELOW_NORMAL_PRIORITY_CLASS} if WINDOWS else {}
    environment = {**os.environ, "PYTHONIOENCODING": "utf-8"}
    if WINDOWS:
        # Without it usdcc's build takes another Python of the same 3.x that the registry has
        # (cmake/modules/FindUSD.cmake).
        environment["Python3_ROOT_DIR"] = sys.base_prefix
    say(f"Building {', '.join(commands)}")
    started, running = time.time(), {}
    for name, command in commands.items():
        log = LOGS / f"{name}.log"
        with log.open("w") as output:
            process = subprocess.Popen([str(part) for part in command], stdout=output, stderr=subprocess.STDOUT, cwd=ROOT,
                                       env=environment, **options)
        running[name] = (process, log)
        print(f"    {name}: {log}", flush=True)
    shown = time.time()
    failed = []
    while running:
        time.sleep(0.5)
        for name, (process, log) in list(running.items()):
            if process.poll() is None:
                continue
            del running[name]
            print(f"    {name}: {'done' if process.returncode == 0 else 'FAILED'} after {time.time() - started:.0f} s", flush=True)
            if process.returncode:
                failed.append((name, log))
        if running and time.time() - shown > 60:
            shown = time.time()
            for name, (_, log) in running.items():
                lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
                print(f"    {name}, {time.time() - started:.0f} s: {lines[-1][:110] if lines else ''}", flush=True)
    for name, log in failed:
        lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
        # MSVC's are "error C2065:", and MSBuild says each one again at its end.
        errors = list(dict.fromkeys(line.strip() for line in lines if re.search(r"\berror( [A-Z]+\d+)? ?:", line, re.IGNORECASE)))[:10]
        print(f"\n--- {name} ({log}) ---", *errors, "...", *lines[-25:], sep="\n")
    if failed:
        fail(f"{', '.join(name for name, _ in failed)} failed. deploy/ is as it was.")


# --- the deploy -------------------------------------------------------------------------------

def _windows_programs():
    """The process id and the program of each process this user may ask about."""
    import ctypes
    from ctypes import wintypes
    kernel = ctypes.WinDLL("kernel32")
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.QueryFullProcessImageNameW.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)]
    ids, used = (wintypes.DWORD * 65536)(), wintypes.DWORD()
    kernel.K32EnumProcesses(ids, ctypes.sizeof(ids), ctypes.byref(used))
    for process_id in ids[:used.value // ctypes.sizeof(wintypes.DWORD)]:
        process = kernel.OpenProcess(0x1000, False, process_id)  # PROCESS_QUERY_LIMITED_INFORMATION
        if not process:
            continue
        name, length = ctypes.create_unicode_buffer(32768), wintypes.DWORD(32768)
        if kernel.QueryFullProcessImageNameW(process, 0, name, ctypes.byref(length)):
            yield str(process_id), name.value
        kernel.CloseHandle(process)


def running_from_deploy():
    """The ids of the processes whose program is in deploy/."""
    if WINDOWS:
        # Windows names a program by its real path, whatever drive or link it was started through.
        folder = os.path.normcase(os.path.realpath(DEPLOY)) + os.sep
        return [process for process, program in _windows_programs() if os.path.normcase(program).startswith(folder)]
    processes = subprocess.run(["ps", "-axo", "pid=,command="], capture_output=True, text=True).stdout.splitlines()
    return [line.split(None, 1)[0] for line in processes if len(line.split(None, 1)) == 2
            and line.split(None, 1)[1].startswith(str(APP) + "/")]


def wait_until_closed():
    """A running usdcc loads libraries as it needs them, so they aren't replaced under it."""
    if running_from_deploy():
        say("The deployed usdcc is running: quit it, and the deploy goes on (Ctrl+C to stop here)")
        while running_from_deploy():
            time.sleep(1)


def move(folder, target):
    """Renames a folder. Windows refuses while a program has a file in it open, or a terminal is
    in it: that is waited for."""
    told = False
    while True:
        try:
            folder.rename(target)
            return
        except PermissionError:
            if not WINDOWS:
                raise
            if not told:
                told = True
                say(f"Something uses {folder}, a terminal in it or a program: close it, and the deploy goes on (Ctrl+C to stop here)")
            time.sleep(1)


def replace(new, old):
    """Puts folder `new` in the place of `old`, which stays if that can't be done."""
    away = BUILD / "replaced"
    if away.exists():
        remove_tree(away)
    old.parent.mkdir(parents=True, exist_ok=True)
    if old.exists():
        move(old, away)
    try:
        move(new, old)
    except BaseException:
        if away.exists():
            away.rename(old)
        raise
    shutil.rmtree(away, ignore_errors=True)


def stage_app(rtx):
    """usdcc as a release has it, in build/stage, made to start in the deploy's profile."""
    stage = BUILD / "stage"
    if WINDOWS:
        app = stage / "usdcc"
        run_logged({"deploy": [sys.executable, "-B", str(USDCC / "tools/deploy.py"), str(app), "--clean"]})
        finish_windows_app(app, rtx)
        return app
    from _macho import sign_app
    run_logged({"deploy": [sys.executable, "-B", str(USDCC / "tools/deploy.py"), str(stage), "--clean"]})
    app = stage / "usdcc.app"
    info = app / "Contents/Info.plist"
    content = plistlib.loads(info.read_bytes())
    # What Finder and `open` start it with; deploy/usdcc sets the same.
    content["LSEnvironment"] = {**content.get("LSEnvironment", {}), "USDCC_TEST_PROFILE": PROFILE}
    info.write_bytes(plistlib.dumps(content))
    sign_app(app)
    return app


def finish_windows_app(app, rtx):
    """What the deploy has and a release hasn't: the Blender mesh tools, and for RTX Render where
    NVIDIA's packages are. And no way to start it at its top that would miss the profile."""
    mesh_tools = USDCC / "build/plugins/blender_mesh_tools"
    if not (mesh_tools / "usdcc-plugin.json").is_file():
        fail(f"The Blender mesh tools aren't built: no {mesh_tools}")
    copy_tree(mesh_tools, app / "plugins/blender_mesh_tools", exclude_files=["*.pdb", "*.lib", "*.exp", "*.ilk"])
    if rtx:
        (app / "plugins/rtx_render/runtime.json").write_text(json.dumps(rtx, indent=2) + "\n", encoding="utf-8")
    (app / "NOT-FOR-DISTRIBUTION.txt").write_text(
        "Made by tools/build_deploy.py for this machine. It has the GPL-covered Blender mesh tools together with\n"
        "plugins that load proprietary renderers, which may not be passed on in one folder. For one that may be,\n"
        "see docs/RELEASE.md in the usdcc repository.\n", encoding="utf-8")
    (app / "usdcc.exe").unlink(missing_ok=True)
    write_windows_launcher(app / "usdcc.cmd", "bin")


def write_windows_launcher(file, folder):
    """A .cmd that starts the usdcc.exe in `folder`, relative to it, in the deploy's profile."""
    # setlocal: a terminal it is run in keeps no profile for the installed usdcc.
    file.write_text(f'@echo off\nsetlocal\nset USDCC_TEST_PROFILE={PROFILE}\nstart "" "%~dp0{folder}\\usdcc.exe" %*\n', encoding="ascii")


def packs_in_app(usd):
    """The packs that are part of the app itself, not downloads. One may be published, and so be in
    the OpenUSD install, only after the first deploy with that OpenUSD."""
    import deploy
    downloads = deploy.published_packs(usd)
    manifests = {file.stem: json.loads(file.read_text(encoding="utf-8")) for file in (usd / "usd-plugins").glob("*.json")}
    return sorted(manifest["asset"] for pack, manifest in manifests.items() if pack not in downloads)


def deploy_all(usd, state, args, rtx):
    import deploy
    app_key = " ".join([source_key("usdcc"), usd.name, *packs_in_app(usd),
                        (USDCC / "external/pyside-install/.asset").read_text().strip(), *rtx.values()])
    new_app = None
    if args.force or state["app"] != app_key or not APP.is_dir():
        new_app = stage_app(rtx)

    say("Packs")
    # What a release offers as downloads (deploy.py's own choice), with the two built here in place
    # of the pinned ones.
    manifests = {pack: (usd, manifest) for pack, manifest in deploy.published_packs(usd).items()}
    for pack in OWN_PACKS:
        folder = BUILD / pack / "pack"
        manifests[pack] = (folder, json.loads((folder / "usd-plugins" / f"{pack}.json").read_text(encoding="utf-8")))
    new_packs = {}
    for pack, (source, manifest) in sorted(manifests.items()):
        key = f"{manifest['asset']} {state['built'].get(pack, '')}"
        if args.force or state["packs"].get(pack) != key or not (PACKS / pack / "usdcc-plugin.json").is_file():
            if WINDOWS:
                deploy.windows_built_pack(pack, source, manifest, BUILD / "packs" / pack)
            else:
                deploy.macos_built_pack(pack, source, manifest, BUILD / "packs" / pack, new_app or APP)
            new_packs[pack] = (BUILD / "packs" / pack, key)

    old_packs = [folder for folder in PACKS.iterdir() if folder.is_dir() and folder.name not in manifests] if PACKS.is_dir() else []
    if new_app or new_packs or old_packs:
        wait_until_closed()
    for folder in old_packs:
        print(f"    {folder.name}: no longer pinned, removed")
        remove_tree(folder)
        state["packs"].pop(folder.name, None)
    for pack, (folder, key) in new_packs.items():
        replace(folder, PACKS / pack)
        state["packs"][pack] = key
    if new_app:
        replace(new_app, APP)
        state["app"] = app_key

    version = app_version()
    write_records(version, manifests)
    prepare_profiles(version)
    write_launcher()
    return version, manifests


def app_version():
    """What the deployed usdcc says its version is; so also that it starts."""
    node = APP / ("bin/usdcc_node.exe" if WINDOWS else "Contents/MacOS/usdcc_node")
    result = subprocess.run([node, "--version", "--no-gpu"], capture_output=True, encoding="utf-8", errors="replace", timeout=120,
                            env={**os.environ, "USDCC_TEST_PROFILE": PROFILE})
    words = result.stdout.split()
    if result.returncode or "usdcc_node" not in words:
        fail(f"The deployed usdcc doesn't start:\n{result.stdout}{result.stderr}")
    return words[words.index("usdcc_node") + 1]


def write_records(version, manifests):
    """pack.json, which usdcc writes last into a pack it installed; without it a pack doesn't count."""
    titles = json.loads((USDCC / "deps/packs.json").read_text(encoding="utf-8"))
    for pack, (_, manifest) in manifests.items():
        (PACKS / pack / "pack.json").write_text(json.dumps({
            "name": pack, "title": titles.get(pack, {}).get("title", pack), "version": manifest.get("version", ""),
            # The release a development build follows, whose packs it uses.
            "usdcc": version.split("+")[0], "platform": PACK_PLATFORM, "content": manifest["asset"], "installed_size": 0,
        }, indent=2) + "\n", encoding="utf-8")


def is_link(path):
    return path.is_symlink() or (WINDOWS and path.is_junction())


def link_folder(link, folder):
    """Makes `link` lead to `folder`: on Windows as a junction, which needs no rights."""
    if WINDOWS:
        made = subprocess.run(["cmd", "/c", "mklink", "/J", str(link), str(folder)], capture_output=True, text=True, errors="replace")
        if made.returncode:
            fail(f"{link} can't be linked to {folder}: {(made.stderr or made.stdout).strip()}")
    else:
        link.symlink_to(folder, target_is_directory=True)


def prepare_profiles(version):
    """The store of packs is deploy/packs, and the settings start as a copy of the user's."""
    if WINDOWS:
        # Data and settings are in one folder there (ui/settings.cpp).
        data = settings = {profile: QT_TEST / f"{profile}_config" for profile in (APP_PROFILE, NODE_PROFILE)}
        own = LOCAL_DATA / "usdcc_config/usdcc.ini"
    else:
        data = {APP_PROFILE: QT_TEST / "Application Support" / APP_PROFILE}
        settings = {profile: QT_TEST / "Preferences" / profile for profile in (APP_PROFILE, NODE_PROFILE)}
        own = Path.home() / "Library/Preferences/usdcc/usdcc.ini"
    store = data[APP_PROFILE] / "packs"
    store.mkdir(parents=True, exist_ok=True)
    link = store / f"{version.split('+')[0]}-{PACK_PLATFORM}"
    for entry in list(store.iterdir()):
        if is_link(entry):
            entry.rmdir() if WINDOWS else entry.unlink()  # the link alone, not what it leads to
    if link.exists():
        fail(f"{link} is a folder, where the link to {PACKS} goes: remove it")
    link_folder(link, PACKS)
    for profile, folder in settings.items():
        if not (folder / "usdcc.ini").exists() and own.is_file():
            folder.mkdir(parents=True, exist_ok=True)
            shutil.copy2(own, folder / "usdcc.ini")
            print(f"    settings of {profile} copied from {own}")


def write_launcher():
    if WINDOWS:
        write_windows_launcher(LAUNCHER, f"{APP.name}\\bin")
        return
    LAUNCHER.write_text("#!/bin/sh\n# Starts the deployed usdcc with all its packs, in its own profile.\n"
                        f'export USDCC_TEST_PROFILE={PROFILE}\nexec "$(dirname "$0")/usdcc.app/Contents/MacOS/usdcc" "$@"\n')
    LAUNCHER.chmod(0o755)


def start():
    if WINDOWS:
        subprocess.Popen([APP / "bin/usdcc.exe"], env={**os.environ, "USDCC_TEST_PROFILE": PROFILE}, stdin=subprocess.DEVNULL,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=Path.home(),
                         creationflags=subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP)
    else:
        subprocess.run(["open", "-n", str(APP)], check=True)


# --- main -------------------------------------------------------------------------------------

def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--init", type=Path, metavar="FOLDER", help="make a workspace in a new or empty folder")
    parser.add_argument("--no-update", action="store_true", help="build what is checked out, without git fetch")
    parser.add_argument("--branch", action="append", default=[], metavar="REPO=BRANCH",
                        help="a branch on GitHub instead of the latest main; repeatable")
    parser.add_argument("--run", action="store_true", help="start usdcc afterwards")
    parser.add_argument("--force", action="store_true", help="deploy everything again, changed or not")
    parser.add_argument("--jobs", type=int, help="parallel compilers per build (default: the core count)")
    parser.add_argument("--ovrtx-root", type=Path, metavar="DIR",
                        help="Windows x64: NVIDIA's ovrtx package, for RTX Render; remembered, as is --ovstage-root")
    parser.add_argument("--ovstage-root", type=Path, metavar="DIR", help="NVIDIA's ovstage package, which goes with it")
    parser.add_argument("--without-rtx", action="store_true", help="no RTX Render, and forget where its packages are")
    # For the script itself: started again after the update, or for one pack.
    parser.add_argument("--updated", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--build-pack", help=argparse.SUPPRESS)
    parser.add_argument("--usd", type=Path, help=argparse.SUPPRESS)
    args = parser.parse_args()

    if ASSET_PLATFORM != "macos-arm64" and not WINDOWS:
        fail("This is for macOS on Apple Silicon and for Windows.")
    # A commit's subject or a compiler's message may have what a redirected output can't show.
    sys.stdout.reconfigure(errors="replace")
    if args.init:
        make_workspace(args.init.expanduser().resolve())
        return
    check_workspace()

    if args.build_pack:
        build_own_pack(args.build_pack, args.usd, args.jobs)
        return

    branches = dict(entry.partition("=")[::2] for entry in args.branch)
    unknown = [repo for repo, branch in branches.items() if repo not in REPOS or not branch]
    if unknown:
        parser.error(f"--branch takes REPO=BRANCH, with REPO one of {', '.join(REPOS)}")
    if branches and args.no_update:
        parser.error("--branch needs an update")
    if not args.updated:
        if not args.no_update:
            update(branches)
        restart()

    started = time.time()
    if not WINDOWS:  # run_logged() has what does it there
        os.nice(10)  # the Mac stays usable meanwhile
    show_checkouts()
    BUILD.mkdir(exist_ok=True)
    state = {"built": {}, "packs": {}, "app": None, "usd": None, "rtx": {}}
    if STATE.is_file():
        state.update(json.loads(STATE.read_text()))
    try:
        rtx = rtx_packages(state, args)
        usd = fetch_dependencies()
        build_all(usd, state, args, rtx)
        version, manifests = deploy_all(usd, state, args, rtx)
    finally:
        STATE.write_text(json.dumps(state, indent=2) + "\n")

    say(f"usdcc {version} is in {DEPLOY} after {time.time() - started:.0f} s, with:")
    for pack, (_, manifest) in sorted(manifests.items()):
        print(f"    {pack:18} {manifest.get('version', '')}{'  (built here)' if pack in OWN_PACKS else ''}")
    if WINDOWS:
        print(f"And the Blender mesh tools{' and RTX Render' if rtx else ''}: for this machine only, not to be passed on.")
    print(f"Start it with: {LAUNCHER if WINDOWS else f'open {APP}'}")
    if args.run:
        start()


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit("\nStopped.")
