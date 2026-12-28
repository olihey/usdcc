"""tools/_macho.py's questions to otool: asked once for each state of a file, as a deploy asks
the same about its libraries thousands of times, and asked again once the file has changed."""

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import _macho


class OtoolAnswersTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.library = Path(folder.name) / "libx.dylib"
        self.library.write_text("one", encoding="utf-8")
        self.runs = []
        patch = mock.patch.object(_macho.subprocess, "run", self.otool)
        patch.start()
        self.addCleanup(patch.stop)

    def otool(self, command, **_):
        """In place of otool: answers with what the file holds."""
        self.runs.append(command)
        return subprocess.CompletedProcess(command, 0, Path(command[2]).read_text(encoding="utf-8"), "")

    def test_same_question_is_asked_once(self):
        self.assertEqual([_macho._otool("-l", self.library) for _ in range(3)], ["one"] * 3)
        self.assertEqual(len(self.runs), 1)

    def test_each_option_is_a_question_of_its_own(self):
        _macho._otool("-l", self.library)
        _macho._otool("-L", self.library)
        self.assertEqual([command[1] for command in self.runs], ["-l", "-L"])

    def test_changed_file_is_asked_about_again(self):
        _macho._otool("-l", self.library)
        self.library.write_text("another", encoding="utf-8")
        self.assertEqual(_macho._otool("-l", self.library), "another")

    def test_replaced_file_is_asked_about_again(self):
        _macho._otool("-l", self.library)
        other = self.library.with_name("other")
        other.write_text("two", encoding="utf-8")
        other.replace(self.library)
        self.assertEqual(_macho._otool("-l", self.library), "two")

    def test_missing_file_fails(self):
        with self.assertRaises(SystemExit):
            _macho._otool("-l", self.library.with_name("missing"))


if __name__ == "__main__":
    unittest.main()
