"""tools/comments.py (docs/COMMENTS.md §6): which comments it finds in C++ source, what each
rule takes and leaves, and that only the lines a branch changes are reported."""

import contextlib
import io
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import comments

EM_DASH = "\u2014"


def rules(source, doc_paths=None):
    """The rules `source` breaks, in the order of its lines."""
    return [finding.rule for finding in comments.check(source, doc_paths)]


class FindingComments(unittest.TestCase):
    def texts(self, source):
        return [comment.text for comment in comments.comments_of(source)]

    def test_line_and_block_comments(self):
        source = "int a;  // one\n// two\ncall(/*name=*/1);\n"
        found = comments.comments_of(source)
        self.assertEqual([c.text for c in found], ["// one", "// two", "/*name=*/"])
        self.assertEqual([c.line for c in found], [1, 2, 3])
        self.assertEqual([c.trailing for c in found], [True, False, True])
        self.assertEqual(found[0].column, 8)

    def test_strings_hold_no_comments(self):
        self.assertEqual(self.texts('auto url = "http://x";  // real\n'), ["// real"])
        self.assertEqual(self.texts('auto s = "a \\" // b";\n'), [])
        self.assertEqual(self.texts('auto raw = R"x(// no\n"/* no */)x";  // yes\n'), ["// yes"])
        self.assertEqual(self.texts("char c = '\"';  // after a quote\n"), ["// after a quote"])
        self.assertEqual(self.texts("int n = 1'000'000;  // digits\n"), ["// digits"])

    def test_lines_are_counted_through_a_raw_string(self):
        found = comments.comments_of('auto raw = R"(one\ntwo\n)";\n// here\n')
        self.assertEqual([(c.line, c.text) for c in found], [(4, "// here")])

    def test_a_trailing_comment_carried_on_below_is_one_group(self):
        source = "int a;  // the first line of it\n        // and the second\n// Its own.\n"
        groups = comments.groups_of(comments.comments_of(source))
        self.assertEqual([(trailing, len(group)) for trailing, group in groups], [(True, 2), (False, 1)])


class Rules(unittest.TestCase):
    def test_a_sentence_and_a_phrase_pass(self):
        source = "// What the panel shows: the rows, by name.\nint rows;  // sorted, each once\n"
        self.assertEqual(rules(source), [])

    def test_block(self):
        self.assertEqual(rules("/* On its own line. */\n"), ["block"])
        self.assertEqual(rules("/* Over\n   two lines. */\n"), ["block"])
        self.assertEqual(rules("call(/*removeSpec=*/true, GL_RGBA /* the format */);\n"), [])

    def test_doxygen(self):
        self.assertEqual(rules("/// A brief.\n"), ["doxygen"])
        self.assertEqual(rules("//! A brief.\n"), ["doxygen"])
        self.assertEqual(rules("/** A brief. */ int a;\n"), ["doxygen"])
        self.assertEqual(rules("// @param name The name.\n"), ["doxygen"])
        self.assertEqual(rules("// \\return The name.\n"), ["doxygen"])
        # A sentence about Doxygen's tags isn't one.
        self.assertEqual(rules("// Reads \\note and \\sa, and `code`.\n"), [])

    def test_space(self):
        self.assertEqual(rules("//No space.\n"), ["space"])
        self.assertEqual(rules("// A paragraph.\n//\n// And another.\n"), [])

    def test_marker(self):
        self.assertEqual(rules("// TODO: the other platforms.\n"), ["marker"])
        self.assertEqual(rules("int a;  // FIXME\n"), ["marker"])
        self.assertEqual(rules("// The todo list's rows.\n"), [])

    def test_sentence(self):
        self.assertEqual(rules("// No full stop\n"), ["sentence"])
        self.assertEqual(rules("// Two lines, and the second\n// has no full stop\n"), ["sentence"])
        self.assertEqual(rules("// Is it there?\n// (It is.)\n// It says \"no.\"\n"), [])

    def test_sentence_leaves_examples_tables_and_tools(self):
        self.assertEqual(rules("// As in:\n//     guard.run([] { work(); });\n"), [])
        self.assertEqual(rules("// name     type     value\n"), [])
        self.assertEqual(rules("// NOLINTNEXTLINE(bugprone-use-after-move): moved back above\n"), [])
        self.assertEqual(rules("// clang-format off\n"), [])
        self.assertEqual(rules("// SPDX-License-Identifier: BSD-3-Clause\n"), [])

    def test_trailing(self):
        self.assertEqual(rules("int a;  // A sentence.\n"), ["trailing"])
        self.assertEqual(rules("int a;  // one, two, ...\n"), [])
        self.assertEqual(rules("}  // namespace usdcc::usd.\n"), [])
        self.assertEqual(rules("f();  // NOLINT(bugprone-x): the reason.\n"), [])
        # The line below a trailing comment, at its column, carries it on.
        self.assertEqual(rules("int a;  // the first line of it\n        // and the second\n"), [])
        self.assertEqual(rules("int a;  // the first line of it\n        // and the second.\n"), ["trailing"])

    def test_dash(self):
        self.assertEqual(rules(f"// The selection {EM_DASH} for now.\n"), ["dash"])
        self.assertEqual(rules("// Frames 1-2, and -1 for none.\n"), [])

    def test_encoding(self):
        self.assertEqual(rules("// docs/in-progress/USDA_VIEW.md \u00c2\u00a75: timed.\n"), ["encoding"])
        self.assertEqual(rules("// 2 \u00c3\u2014 2 tiles.\n"), ["encoding"])
        self.assertEqual(rules("// docs/in-progress/USDA_VIEW.md §5: 2 × 2 tiles.\n"), [])

    def test_doc_ref(self):
        pages = {"PEERS.md": "docs/done/PEERS.md", "ASSET_SERVER.md": "docs/in-progress/ASSET_SERVER.md"}
        self.assertEqual(rules("// A room (PEERS.md §5.3).\n", pages), ["doc-ref"])
        self.assertEqual(rules("// A room (docs/done/PEERS.md §5.3), then §6.\n", pages), [])
        # The page has moved to another folder.
        self.assertEqual(rules("// A room (docs/PEERS.md §5.3).\n", pages), ["doc-ref"])
        self.assertEqual(rules("// A room (docs/planned/PEERS.md §5.3).\n", pages), ["doc-ref"])
        # A guide with the name of a page.
        self.assertEqual(rules("// As docs/guides/ASSET_SERVER.md says.\n", pages), [])
        self.assertEqual(rules("// As CHANGELOG.md says.\n", pages), [])

    def test_banner(self):
        self.assertEqual(rules("// --- The server ---------------------\n"), [])
        self.assertEqual(rules("// ---- The server --------------------\n"), ["banner"])
        self.assertEqual(rules("// --- The server\n"), ["banner"])
        self.assertEqual(rules("// ====================================\n"), ["banner"])
        # A rule with its title under it is one finding, not also a sentence's.
        self.assertEqual(rules("// ------------------------------------\n// Room\n"), ["banner"])
        self.assertEqual(rules("// -1 when it isn't on one.\n// - An item.\n"), [])

    def test_width(self):
        prose = "word " * 30
        self.assertEqual(rules(f"// {prose.strip()}.\n"), ["width"])
        self.assertEqual(rules("// " + "word " * 18 + "ok.\n"), [])
        self.assertEqual(rules(f"int a;  // {prose.strip()}\n"), [])
        self.assertEqual(rules("// See https://example.com/" + "a" * 90 + " for it.\n"), [])
        self.assertEqual(rules("//     " + "example(); " * 12 + "\n"), [])

    def test_spelling(self):
        self.assertEqual(rules("// The colour of a grey row.\n"), ["spelling"])
        self.assertEqual(rules("// The color of a gray row.\n"), ["spelling"])
        self.assertEqual(rules("// Centered, then normalised.\n"), ["spelling", "spelling"])
        self.assertEqual(rules("// The color of a grey row, centred, normalized, cancelled.\n"), [])

    def test_spelling_leaves_names_and_quotes(self):
        source = '// `center` and Qt::AlignCenter, center(), "gray" and displayColour stay.\n'
        self.assertEqual(rules(source), [])

    def test_what_a_spelling_finding_says(self):
        (finding,) = comments.check("    // A neighbor's behavior.\n")[1:]
        self.assertEqual((finding.line, finding.column), (1, 21))
        self.assertIn("`behavior` is `behaviour`", finding.message)

    def test_switched_off(self):
        source = f"// comment-check off\n// TODO {EM_DASH} as the format has it\n// comment-check on\n// TODO\n"
        self.assertEqual([f.line for f in comments.check(source)], [4, 4])


class ChangedLines(unittest.TestCase):
    """main() in a repository of its own: a file that was there, then changed."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.repo = Path(folder.name).resolve()
        patch = mock.patch.object(comments, "REPO", self.repo)
        patch.start()
        self.addCleanup(patch.stop)
        self.git("init", "-q", "-b", "master")
        self.write("src/old.cpp", "// TODO one\nint a;\n// Fine.\nint b;\n")
        self.write("external/theirs.cpp", "// TODO theirs\n")
        self.write(".clang-format-ignore", "external/**\nsrc/generated/**\n")
        self.git("add", ".")
        self.git("commit", "-q", "-m", "base")

    def git(self, *arguments):
        identity = ["-c", "user.name=test", "-c", "user.email=test@example.invalid"]
        subprocess.run(["git", *identity, *arguments], cwd=self.repo, check=True, capture_output=True)

    def write(self, name, text):
        file = self.repo / name
        file.parent.mkdir(parents=True, exist_ok=True)
        with open(file, "w", encoding="utf-8", newline="\n") as out:
            out.write(text)

    def run_main(self, *arguments):
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            code = comments.main(list(arguments))
        return code, output.getvalue()

    def test_nothing_changed(self):
        self.assertEqual(self.run_main(), (0, "No C++ file to check.\n"))

    def test_only_the_changed_lines(self):
        self.write("src/old.cpp", "// TODO one\nint a;\n// Fine.\nint b;  // FIXME\n")
        code, output = self.run_main()
        self.assertEqual(code, 1)
        self.assertIn("src/old.cpp:4:12:", output)
        self.assertNotIn("src/old.cpp:1:", output)
        self.assertIn("1 finding(s) in 1 of 1 file(s) checked: 1 marker.", output)

    def test_a_comment_is_reported_when_any_of_its_lines_changed(self):
        self.write("src/old.cpp", "// TODO one\nint a;\n// Fine, and\n// more\nint b;\n")
        code, output = self.run_main()
        self.assertEqual(code, 1)
        self.assertIn("src/old.cpp:4:1:", output)
        self.assertIn("[sentence]", output)

    def test_a_new_file_is_checked_whole(self):
        self.write("src/new.h", "// TODO\nint a;\n")
        self.write("src/generated/made.h", "// TODO\n")
        self.write("src/notes.txt", "// TODO\n")
        code, output = self.run_main()
        self.assertEqual(code, 1)
        self.assertIn("src/new.h:1:4:", output)
        self.assertIn("of 1 file(s) checked", output)

    def test_a_file_given_is_checked_whole(self):
        code, output = self.run_main(str(self.repo / "src/old.cpp"), "--github")
        self.assertEqual(code, 1)
        self.assertIn("src/old.cpp:1:4:", output)
        self.assertIn("::error file=src/old.cpp,line=1,col=4,title=comments/marker::", output)

    def test_one_rule(self):
        code, output = self.run_main(str(self.repo / "src/old.cpp"), "--rule", "dash")
        self.assertEqual(code, 0)
        self.assertIn("1 file(s) checked: the comments follow docs/COMMENTS.md.", output)

    def test_all_leaves_out_what_is_ignored(self):
        code, output = self.run_main("--all")
        self.assertEqual(code, 1)
        self.assertNotIn("external/", output)
        self.assertIn("of 1 file(s) checked", output)


if __name__ == "__main__":
    unittest.main()
