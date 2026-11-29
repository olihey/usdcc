"""Makes the user guide (docs/USER_GUIDE.md): its screenshots, taken in the built app, and its site.

    python tools/user_guide.py screenshots   # docs/user/pages/images/*.png, from the app
    python tools/user_guide.py network-screenshots   # the render network's, with a relay, queue and node
    python tools/user_guide.py build         # the site, into docs/user/site
    python tools/user_guide.py serve         # the site at http://127.0.0.1:8000, rebuilt on a change

`screenshots` starts the usdcc that tools/build.py built, with a profile of its own
(USDCC_TEST_PROFILE) and no plugins or startup scripts, and runs docs/user/screenshots.py in
it; the app quits when the pictures are written. It needs a display the viewport can draw
on, but nothing has to be in front: the pictures are the window's own (usdcc.app.grab_window()).

`network-screenshots` runs docs/user/network_screenshots.py twice, with the programs around it
on this machine's loopback: a relay (usdcc_peers.relay), a usdcc_node serve joining a room the
app hosts through it, then a usdcc_node queue with a node, which the app sends a frame to. The
queue's web page is taken with a Chromium browser (Edge, Chrome or Brave) when there is one.
--queue-output is where the queue writes its frames, which its web page shows.

`build` and `serve` run MkDocs at the versions docs/user/requirements.txt pins: through uv
when there is one on PATH, else the mkdocs of the Python that runs this script
(`pip install -r docs/user/requirements.txt`).

Standard library only.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import secrets
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from _common import CONFIGURATIONS, MACOS, REPO, WINDOWS, cache_value, fail, run  # noqa: E402
import build  # noqa: E402

GUIDE = REPO / "docs/user"
IMAGES = GUIDE / "pages/images"
SCRIPT = GUIDE / "screenshots.py"
PROFILE = "userguide"


def app_environment(profile):
    """The environment to run the built usdcc and usdcc_node in, as tools/build.py launches
    them: USD's libraries and plugins aren't beside a build's programs."""
    environment = dict(os.environ)
    environment["USDCC_TEST_PROFILE"] = profile
    environment["USDCC_GUIDE_IMAGES"] = str(IMAGES)
    environment["USDCC_GUIDE_REPO"] = str(REPO)
    usd_install = cache_value(build.BUILD_DIR, "USD_INSTALL")
    if usd_install:
        if not MACOS:
            variable = "PATH" if WINDOWS else "LD_LIBRARY_PATH"
            folders = [os.path.join(usd_install, "lib")] + ([os.path.join(usd_install, "bin")] if WINDOWS else [])
            environment[variable] = os.pathsep.join(folders + [environment.get(variable, "")]).rstrip(os.pathsep)
        environment["PXR_PLUGINPATH_NAME"] = os.path.join(usd_install, "plugin", "usd")
    return environment


def screenshots(args):
    exe = build.executable(args.configuration)
    if not exe.exists():
        fail(f"{exe} isn't built; run tools/build.py first.")
    environment = app_environment(PROFILE)
    if args.only:
        environment["USDCC_GUIDE_ONLY"] = ",".join(args.only)
    IMAGES.mkdir(parents=True, exist_ok=True)
    report = IMAGES / ".screenshots.log"
    report.unlink(missing_ok=True)
    command = [str(exe), "--no-startup-scripts", "--no-plugins", "--script", str(SCRIPT)]
    print("Taking the screenshots in", exe)
    try:
        subprocess.run(command, env=environment, timeout=args.timeout)
    except subprocess.TimeoutExpired:
        fail(f"usdcc was still running after {args.timeout} s; it was stopped.")
    # The script's own account: the app's exit code says nothing about the pictures.
    text = report.read_text(encoding="utf-8") if report.exists() else ""
    report.unlink(missing_ok=True)
    print(text, end="")
    if "done" not in text.splitlines()[-1:]:
        fail("The screenshots weren't all taken.")


def short_fingerprint(fingerprint):
    """abcd-efgh, as --trust and --accept take it."""
    return f"{fingerprint[:4]}-{fingerprint[4:8]}"


def wait_for(condition, seconds, what):
    end = time.time() + seconds
    while time.time() < end:
        value = condition()
        if value:
            return value
        time.sleep(0.25)
    fail(f"Waited {seconds} s for {what}.")


def stop(process):
    if process.poll() is None:
        process.send_signal(signal.CTRL_BREAK_EVENT if WINDOWS else signal.SIGINT)
        try:
            process.wait(10)
        except subprocess.TimeoutExpired:
            process.kill()


def browser():
    """A Chromium browser that takes a screenshot headless, or None."""
    candidates = ["/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge",
                  "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
                  "/Applications/Brave Browser.app/Contents/MacOS/Brave Browser"] if MACOS else []
    candidates += [shutil.which(name) for name in ("msedge", "google-chrome", "chromium", "chrome") if shutil.which(name)]
    return next((path for path in candidates if path and os.path.exists(path)), None)


def network_screenshots(args):
    exe = build.executable(args.configuration)
    node = exe.with_name("usdcc_node" + (".exe" if WINDOWS else ""))
    if not exe.exists() or not node.exists():
        fail(f"{exe} or {node.name} isn't built; run tools/build.py first.")
    work = Path(tempfile.mkdtemp(prefix="usdcc-guide-"))
    print("Working in", work)
    script = GUIDE / "network_screenshots.py"
    node_environment = app_environment(PROFILE + "-node")
    keys = {name: str(work / f"{name}.key") for name in ("node", "queue")}
    processes = []

    def start(command, log, environment=None):
        with open(work / log, "w", encoding="utf-8") as output:
            process = subprocess.Popen([str(part) for part in command], stdout=output, stderr=subprocess.STDOUT,
                                       env=environment, cwd=work,
                                       creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if WINDOWS else 0)
        processes.append(process)
        return process

    def app(scenario, **extra):
        environment = app_environment(PROFILE + "-artist")
        environment["USDCC_GUIDE_SCENARIO"] = scenario
        environment["USDCC_GUIDE_WORK"] = str(work)
        environment.update(extra)
        result = subprocess.run([str(exe), "--no-startup-scripts", "--no-plugins", "--script", str(script)],
                                env=environment, timeout=args.timeout, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        report = json.loads((work / f"{scenario}.json").read_text(encoding="utf-8"))
        print(f"{scenario}: {'done' if report.get('done') else 'FAILED'}")
        if not report.get("done"):
            print(report.get("error_trace", ""))
            fail(f"The {scenario} screenshots weren't all taken; the logs are in {work}.")
        return result

    try:
        # 0. A frame from usdcc_node render, as the how-to's first guide renders it.
        subprocess.run([str(node), "render", str(GUIDE / "pages/sample/table.usda"), "--renderer", "HdEmbreeRendererPlugin",
                        "--frames", "1", "--resolution", "640x360", "--format", "png",
                        "--output", str(work / "render/table.####.png")],
                       env=node_environment, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=300, check=True)
        shutil.copyfile(work / "render/table.0001.png", IMAGES / "node-render.png")
        print("node render: done")

        # 1. A relay, a room the app hosts through it, and a node joining by its link.
        token = secrets.token_hex(16)
        (work / "relay.token").write_text(token, encoding="utf-8")
        if shutil.which("uv"):
            relay_command = ["uv", "run", "--quiet", "--with", REPO / "src/usdcc_peers", "python"]
        else:
            relay_command = [sys.executable]
        relay = start(relay_command + ["-m", "usdcc_peers.relay", "--address", "127.0.0.1", "--port", "0", "--print-port",
                                       "--token-file", work / "relay.token"], "relay.log")
        port = wait_for(lambda: re.search(r'"port": (\d+)', (work / "relay.log").read_text()), 60, "the relay")[1]
        link_file = work / "link.json"
        # The app runs in the foreground; the node starts once the app's room is on the relay.
        def start_node_when_hosted():
            room = json.loads(wait_for(lambda: link_file.exists() and link_file.read_text(), 120, "the app's room"))
            return start([node, "serve", "--join", room["link"], "--trust", short_fingerprint(room["fingerprint"]),
                          "--name", "Farm 01", "--key-file", keys["node"], "--inbox", work / "inbox"],
                         "node-relay.log", node_environment)

        node_started = {}
        watcher = threading.Thread(target=lambda: node_started.setdefault("node", start_node_when_hosted()), daemon=True)
        watcher.start()
        app("relay", USDCC_GUIDE_RELAY=f"ws://127.0.0.1:{port}", USDCC_GUIDE_RELAY_TOKEN=token)
        watcher.join(5)
        if "node" in node_started:
            stop(node_started["node"])
        stop(relay)

        # 2. A queue server, a node rendering for it, and the app sending it a frame.
        output = Path(args.queue_output).resolve() if args.queue_output else work / "renders"
        output.mkdir(parents=True, exist_ok=True)
        # The artist's fingerprint, to --accept: the relay run printed it.
        artist_fingerprint = json.loads(link_file.read_text(encoding="utf-8"))["fingerprint"]
        queue = start([node, "queue", "--host-room", "Studio queue", "--name", "Studio queue", "--local",
                       "--accept", short_fingerprint(artist_fingerprint), "--key-file", keys["queue"],
                       "--state", work / "queue-state", "--output-root", output,
                       "--web", "0", "--web-token-file", work / "web.token"], "queue.log", node_environment)
        log = lambda: (work / "queue.log").read_text(encoding="utf-8", errors="replace")
        wait_for(lambda: re.search(r"^web (\S+)", log(), re.M), 60, "the queue")
        queue_link = re.search(r"^link (\S+)", log(), re.M)[1]
        queue_fingerprint = re.search(r"fingerprint (\S+) ", log())[1]
        web = re.search(r"^web (\S+)", log(), re.M)[1]
        serving = start([node, "serve", "--join", queue_link, "--trust", queue_fingerprint, "--name", "Farm 01",
                         "--key-file", keys["node"], "--inbox", work / "inbox"], "node-queue.log", node_environment)
        wait_for(lambda: "joined" in (work / "node-queue.log").read_text(errors="replace"), 60, "the node")
        app("queue", USDCC_GUIDE_QUEUE_LINK=queue_link)

        chromium = browser()
        if chromium:
            subprocess.run([chromium, "--headless=new", f"--user-data-dir={work / 'browser'}", "--no-first-run",
                            "--hide-scrollbars", "--window-size=1100,380", "--force-device-scale-factor=2",
                            "--virtual-time-budget=6000", f"--screenshot={IMAGES / 'queue-web-page.png'}", web],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
            print("queue web page: done")
        else:
            print("queue web page: skipped, no Chromium browser found")
        stop(serving)
        stop(queue)
    finally:
        for process in processes:
            stop(process)
    shutil.rmtree(work, ignore_errors=True)


def mkdocs(arguments):
    requirements = GUIDE / "requirements.txt"
    if shutil.which("uvx"):
        command = ["uvx", "--with-requirements", requirements, "mkdocs"]
    else:
        command = [sys.executable, "-m", "mkdocs"]
    run(command + arguments + ["--config-file", GUIDE / "mkdocs.yml"])


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    commands = parser.add_subparsers(dest="command", required=True)
    shots = commands.add_parser("screenshots", help="take the guide's screenshots in the built app")
    shots.add_argument("--configuration", choices=CONFIGURATIONS, default="RelWithDebInfo",
                       help="the build to run (default: RelWithDebInfo)")
    shots.add_argument("--only", action="append", metavar="NAME",
                       help="take only this picture (its file's name without .png), repeatable")
    shots.add_argument("--timeout", type=int, default=300, help="seconds to give the app (default: 300)")
    network = commands.add_parser("network-screenshots", help="take the render network's screenshots, with a relay, "
                                                              "a queue server and a node on this machine")
    network.add_argument("--configuration", choices=CONFIGURATIONS, default="RelWithDebInfo",
                         help="the build to run (default: RelWithDebInfo)")
    network.add_argument("--queue-output", metavar="FOLDER",
                         help="where the queue writes its frames, which its web page shows (default: a temporary folder)")
    network.add_argument("--timeout", type=int, default=600, help="seconds to give each app run (default: 600)")
    commands.add_parser("build", help="build the site into docs/user/site")
    commands.add_parser("serve", help="serve the site locally, rebuilding it on a change")
    args = parser.parse_args()
    if args.command == "screenshots":
        screenshots(args)
    elif args.command == "network-screenshots":
        network_screenshots(args)
    elif args.command == "build":
        mkdocs(["build", "--clean"])
    else:
        mkdocs(["serve"])


if __name__ == "__main__":
    main()
