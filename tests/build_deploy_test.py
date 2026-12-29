"""tools/build_deploy.py's hold on the clones it switches: only in a workspace, never over
uncommitted changes, and never to a usdcc without the script. With small repositories in place
of GitHub's: nothing is downloaded or built. And the profile and the folders of its deploy."""

import contextlib
import io
import json
import shutil
import subprocess
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import build_deploy


def git(folder, *arguments):
    identity = ["-c", "user.name=Test", "-c", "user.email=test@example.com", "-c", "commit.gpgsign=false"]
    return subprocess.run(["git", "-C", str(folder), *identity, *arguments], check=True, capture_output=True, text=True).stdout.strip()


def commit(repo, name, text):
    file = repo / name
    file.parent.mkdir(parents=True, exist_ok=True)
    file.write_text(text, encoding="utf-8")
    git(repo, "add", "-A")
    git(repo, "commit", "-q", "-m", name)
    return git(repo, "rev-parse", "HEAD")


class WorkspaceTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.top = Path(folder.name).resolve()
        self.github = self.top / "github"
        self.first = {}
        for repo, main in build_deploy.REPOS.items():
            (self.github / f"{repo}.git").mkdir(parents=True)
            git(self.github / f"{repo}.git", "init", "-q", "-b", main)
            self.first[repo] = commit(self.github / f"{repo}.git", "README.md", repo)
        # A branch from before the script was in usdcc.
        git(self.github / "usdcc.git", "branch", "old")
        self.first["usdcc"] = commit(self.github / "usdcc.git", build_deploy.SCRIPT, "")
        self.workspace = self.top / "workspace"
        for name, value in {"GITHUB": str(self.github), "ROOT": self.workspace, "USDCC": self.workspace / "usdcc",
                            "REPO": self.workspace / "usdcc"}.items():
            patch = mock.patch.object(build_deploy, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        output = contextlib.redirect_stdout(io.StringIO())
        output.__enter__()
        self.addCleanup(output.__exit__, None, None, None)

    def heads(self):
        return {repo: git(self.workspace / repo, "rev-parse", "HEAD") for repo in build_deploy.REPOS}

    def make(self):
        build_deploy.make_workspace(self.workspace)
        build_deploy.update({})

    def test_new_workspace_has_the_latest_main_of_each(self):
        self.make()
        build_deploy.check_workspace()
        self.assertEqual(self.heads(), self.first)
        script = self.workspace / "usdcc" / build_deploy.SCRIPT
        if build_deploy.WINDOWS:
            command = (self.workspace / "build_deploy.cmd").read_text(encoding="ascii")
            self.assertIn(f'"{script}"', command.replace("%~dp0", f"{self.workspace}\\"))
        else:
            self.assertEqual((self.workspace / "build_deploy.py").resolve(), script)

    def test_folder_with_files_is_not_made_a_workspace(self):
        self.workspace.mkdir()
        (self.workspace / "mine.txt").write_text("mine", encoding="utf-8")
        with self.assertRaises(SystemExit):
            build_deploy.make_workspace(self.workspace)
        self.assertEqual([file.name for file in self.workspace.iterdir()], ["mine.txt"])

    def test_clone_outside_a_workspace_is_refused(self):
        self.make()
        (self.workspace / build_deploy.MARKER).unlink()
        with self.assertRaises(SystemExit):
            build_deploy.check_workspace()

    def test_other_clone_in_a_workspace_is_refused(self):
        self.make()
        with mock.patch.object(build_deploy, "REPO", self.workspace / "another"), self.assertRaises(SystemExit):
            build_deploy.check_workspace()

    def test_branch_and_back_to_the_latest_main(self):
        self.make()
        repo = self.github / "usdcc-render.git"
        git(repo, "checkout", "-q", "-b", "feat/x")
        feature = commit(repo, "feature.txt", "x")
        git(repo, "checkout", "-q", "main")
        latest = commit(repo, "main.txt", "more")
        build_deploy.update({"usdcc-render": "feat/x"})
        self.assertEqual(self.heads(), {**self.first, "usdcc-render": feature})
        build_deploy.update({})
        self.assertEqual(self.heads(), {**self.first, "usdcc-render": latest})

    def test_nothing_is_switched_when_one_has_changes(self):
        self.make()
        commit(self.github / "usdcc.git", "more.txt", "more")
        changed = self.workspace / "usdcc-line-render/README.md"
        changed.write_text("mine", encoding="utf-8")
        with self.assertRaises(SystemExit):
            build_deploy.update({})
        self.assertEqual(self.heads(), self.first)
        self.assertEqual(changed.read_text(encoding="utf-8"), "mine")

    def test_unknown_branch_is_refused(self):
        self.make()
        with self.assertRaises(SystemExit):
            build_deploy.update({"usdcc-render": "nothing"})
        self.assertEqual(self.heads(), self.first)

    def test_usdcc_branch_without_the_script_is_refused(self):
        self.make()
        with self.assertRaises(SystemExit):
            build_deploy.update({"usdcc": "old"})
        self.assertEqual(self.heads(), self.first)


class DeployTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.top = Path(folder.name).resolve()
        self.deploy, self.packs = self.top / "deploy", self.top / "deploy/packs"
        for name, value in {"BUILD": self.top / "build", "DEPLOY": self.deploy, "PACKS": self.packs, "USDCC": self.top / "usdcc",
                            "QT_TEST": self.top / "qttest", "LOCAL_DATA": self.top / "local"}.items():
            patch = mock.patch.object(build_deploy, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        home = mock.patch.object(Path, "home", return_value=self.top / "home")
        home.start()
        self.addCleanup(home.stop)
        output = contextlib.redirect_stdout(io.StringIO())
        output.__enter__()
        self.addCleanup(output.__exit__, None, None, None)
        (self.packs / "one").mkdir(parents=True)
        (self.packs / "one/pack.json").write_text("{}", encoding="utf-8")
        (self.top / "build").mkdir()

    def links(self):
        return {link.name: link for link in (self.top / "qttest").rglob("packs/*") if build_deploy.is_link(link)}

    def test_a_pack_of_the_app_published_later_is_seen(self):
        usd = self.top / "usd"
        (usd / "usd-plugins").mkdir(parents=True)

        def publish(pack, kind):
            (usd / "usd-plugins" / f"{pack}.json").write_text(json.dumps(
                {"name": pack, "asset": f"{pack}-1", "set": kind, "files": []}), encoding="utf-8")

        publish("cycles", "optional")
        self.assertEqual(build_deploy.packs_in_app(usd), [])
        publish("adobe-fileformats", "standard")
        self.assertEqual(build_deploy.packs_in_app(usd), ["adobe-fileformats-1"])

    def test_the_store_of_packs_leads_to_the_deploy(self):
        build_deploy.prepare_profiles("26.12.1+3.abc")
        platform = build_deploy.PACK_PLATFORM
        self.assertEqual(list(self.links()), [f"26.12.1-{platform}"])
        self.assertTrue((self.links()[f"26.12.1-{platform}"] / "one/pack.json").is_file())
        # A new version's takes its place, and the packs stay.
        build_deploy.prepare_profiles("26.12.2")
        self.assertEqual(list(self.links()), [f"26.12.2-{platform}"])
        self.assertTrue((self.packs / "one/pack.json").is_file())

    def test_a_folder_in_the_place_of_the_link_is_left(self):
        build_deploy.prepare_profiles("26.12.1")
        link = self.links()[f"26.12.1-{build_deploy.PACK_PLATFORM}"]
        folder = link.with_name(link.name.replace("26.12.1", "26.12.2"))
        (folder / "mine").mkdir(parents=True)
        with self.assertRaises(SystemExit):
            build_deploy.prepare_profiles("26.12.2")
        self.assertTrue((folder / "mine").is_dir())

    def test_settings_are_copied_once(self):
        own = self.top / ("local/usdcc_config" if build_deploy.WINDOWS else "home/Library/Preferences/usdcc") / "usdcc.ini"
        own.parent.mkdir(parents=True)
        own.write_text("first", encoding="utf-8")
        build_deploy.prepare_profiles("26.12.1")
        copies = list((self.top / "qttest").rglob("usdcc.ini"))
        self.assertEqual(len(copies), 2)  # usdcc's and usdcc_node's
        copies[0].write_text("changed", encoding="utf-8")
        own.write_text("second", encoding="utf-8")
        build_deploy.prepare_profiles("26.12.1")
        self.assertEqual(sorted(copy.read_text(encoding="utf-8") for copy in copies), ["changed", "first"])

    def test_replace_keeps_the_old_one_when_the_new_one_cannot_come(self):
        old = self.packs / "one"
        with self.assertRaises(FileNotFoundError):
            build_deploy.replace(self.top / "nothing", old)
        self.assertTrue((old / "pack.json").is_file())
        new = self.top / "build/new"
        new.mkdir()
        build_deploy.replace(new, old)
        self.assertEqual(list(old.iterdir()), [])
        self.assertFalse(new.exists())

    @unittest.skipUnless(build_deploy.WINDOWS, "Windows' own way to find programs")
    def test_a_program_of_the_deploy_is_found_while_it_runs(self):
        self.assertEqual(build_deploy.running_from_deploy(), [])
        program = self.deploy / "waits.exe"
        shutil.copy2(Path(shutil.which("waitfor")), program)
        process = subprocess.Popen([program, "/t", "60", "usdccBuildDeployTest"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            self.assertEqual(build_deploy.running_from_deploy(), [str(process.pid)])
        finally:
            process.kill()
            process.wait()
        self.assertEqual(build_deploy.running_from_deploy(), [])

    @unittest.skipUnless(build_deploy.WINDOWS, "a .cmd")
    def test_the_launcher_sets_the_profile_for_usdcc_alone(self):
        build_deploy.write_windows_launcher(self.deploy / "usdcc.cmd", "usdcc\\bin")
        lines = (self.deploy / "usdcc.cmd").read_text(encoding="ascii").splitlines()
        self.assertLess(lines.index("setlocal"), lines.index("set USDCC_TEST_PROFILE=deploy"))
        self.assertEqual(lines[-1], 'start "" "%~dp0usdcc\\bin\\usdcc.exe" %*')

    def test_rtx_packages_are_remembered_and_checked(self):
        pins = self.top / "usdcc/deps/rtx-native.json"
        pins.parent.mkdir(parents=True)
        pins.write_text(json.dumps({name: {"build": f"{name}-1"} for name in build_deploy.RTX_PACKAGES}), encoding="utf-8")
        roots = {}
        for name in build_deploy.RTX_PACKAGES:
            roots[name] = self.top / name
            roots[name].mkdir()
            (roots[name] / f"{name}-build-info.json").write_text(json.dumps({"build_string": f"{name}-1"}), encoding="utf-8")

        def arguments(ovrtx=None, ovstage=None, without=False):
            return types.SimpleNamespace(ovrtx_root=ovrtx, ovstage_root=ovstage, without_rtx=without)

        state = {"rtx": {}}
        with mock.patch.object(build_deploy, "ASSET_PLATFORM", "win64"):
            self.assertEqual(build_deploy.rtx_packages(state, arguments()), {})
            with self.assertRaises(SystemExit):
                build_deploy.rtx_packages(state, arguments(ovrtx=roots["ovrtx"]))
            wanted = {name: str(folder) for name, folder in roots.items()}
            self.assertEqual(build_deploy.rtx_packages(state, arguments(**roots)), wanted)
            self.assertEqual(build_deploy.rtx_packages(state, arguments()), wanted)
            # Another build than the pinned one isn't built with.
            (roots["ovrtx"] / "ovrtx-build-info.json").write_text(json.dumps({"build_string": "ovrtx-2"}), encoding="utf-8")
            with self.assertRaises(SystemExit):
                build_deploy.rtx_packages(state, arguments())
            self.assertEqual(build_deploy.rtx_packages(state, arguments(without=True)), {})
            self.assertEqual(build_deploy.rtx_packages(state, arguments()), {})


if __name__ == "__main__":
    unittest.main()
