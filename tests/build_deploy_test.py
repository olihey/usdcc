"""tools/build_deploy.py's hold on the clones it switches: only in a workspace, never over
uncommitted changes, and never to a usdcc without the script. With small repositories in place
of GitHub's: nothing is downloaded or built."""

import contextlib
import io
import subprocess
import sys
import tempfile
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
        self.assertEqual((self.workspace / "build_deploy.py").resolve(), self.workspace / "usdcc" / build_deploy.SCRIPT)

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


if __name__ == "__main__":
    unittest.main()
