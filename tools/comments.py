"""Checks the comments of usdcc's C++ against docs/COMMENTS.md, or says which don't follow it.

Without files, it takes the lines this branch changes against master: committed, staged,
unstaged or new. A comment that was there before is left alone until one of its lines
changes. .clang-format-ignore leaves out vendored and generated code.

    python tools/comments.py                           # the lines this branch changes
    python tools/comments.py src/cpp/usd/src/stage.cpp # every comment of a file
    python tools/comments.py --all                     # every file of src/, tests/ and tools/
    python tools/comments.py --all --rule dash         # one rule only
    python tools/comments.py --list-rules

It exits with 1 on any finding, 0 otherwise. Only what a script can tell is checked: the
form of a comment, not whether it says something worth saying (docs/COMMENTS.md §2).
Nothing is checked between `// comment-check off` and `// comment-check on`.

Standard library only, as the other tools are: CI runs it without installing anything.
"""

from __future__ import annotations

import argparse
import collections
import fnmatch
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from _common import REPO, fail

SUFFIXES = (".cpp", ".cc", ".cxx", ".mm", ".h", ".hpp", ".hxx", ".inl")
# usdcc's own code, as tools/format.py takes it; .clang-format-ignore takes out what isn't.
CHECKED_DIRS = ("src", "tests", "tools")
IGNORE_FILE = ".clang-format-ignore"
# The column an own-line comment wraps at (docs/COMMENTS.md §3).
WIDTH = 100

RULES = {
    "block": "a comment is `//`; `/* */` only names an argument or a value inside a line",
    "doxygen": "no Doxygen: `//`, and the parameters named in the sentence",
    "space": "one space after `//`",
    "marker": "no TODO, FIXME, HACK or XXX: work left to do goes in an issue",
    "sentence": "a comment on its own line is a sentence, and ends with a full stop",
    "trailing": "a comment after code is a short phrase without a full stop; "
    "a sentence goes on its own line above",
    "dash": "no em dash: a colon, a comma or two sentences",
    "encoding": "mis-encoded text: the file went through the wrong encoding once",
    "doc-ref": "a page of docs/ is named with the folder it is in",
    "banner": "a section banner is `// --- Title ---`, the dashes as long as you like",
    "width": f"a comment on its own line wraps at {WIDTH} columns",
    "spelling": "British spelling with -ize, and `color` as USD has it",
}

Comment = collections.namedtuple("Comment", "line column text is_block trailing followed")
Finding = collections.namedtuple("Finding", "line column rule message first last")

# Comments that are instructions to a tool, not prose.
DIRECTIVE = re.compile(
    r"\s*(NOLINT|clang-format (off|on)\b|comment-check (off|on)\b|IWYU pragma|SPDX-|Copyright\b)"
)
SWITCH = re.compile(r"//\s*comment-check (off|on)\s*$")
BANNER_START = re.compile(r"\s?[-=*#~_]{3,}")
BANNER = re.compile(r" --- \S.* -{3,}$")
# A tag where Doxygen wants it, at the start of a line: a sentence that names one isn't one.
DOXYGEN_TAG = re.compile(
    r"[\s*]*([@\\](?:param|tparam|brief|returns?|details|note|see|file|class|struct|throws?))\b"
)
MARKER = re.compile(r"\b(TODO|FIXME|HACK|XXX)\b")
# What UTF-8 read as Latin-1 or Windows-1252 leaves behind, and the replacement character.
EM_DASH = "\u2014"
MIS_ENCODED = re.compile("\u00c3[^\\sA-Za-z]|\u00c2[^\\sA-Za-z]|\u00e2\u20ac|\ufffd")
DOC_NAME = re.compile(r"(?<![\w/.-])([A-Z][A-Z0-9_]*\.md)\b")
DOC_PATH = re.compile(r"(?<![\w/.-])(docs/(?:[a-z-]+/)*)([A-Z][A-Z0-9_]*\.md)\b")
DOC_GUIDES = "docs/guides/"
SENTENCE_END = re.compile(r"[.?!][)\"'`\]]*$")
# A line of a comment that is an example, a table or a drawing, not prose.
LAID_OUT = re.compile(r"\s{3,}\S|\t|.*\S\s{3,}\S")
# A word that names something in the code, which is spelled as the code spells it.
CODE_WORD = re.compile(r"[_:()<>\[\]{}./\\=#@$%&*+|~^]|[a-z][A-Z]|\d")
QUOTED = re.compile(r"`[^`]*`|\"[^\"]*\"")

IZE = (
    "author|capital|categor|custom|final|general|initial|local|maxim|minim|normal|optim|"
    "organ|parametr|priorit|recogn|sanit|serial|special|summar|synchron|token|util|visual"
)
# (the word as it shouldn't be spelled, what to put for group 0 given the match).
SPELLING = (
    (re.compile(r"colour\w*"), lambda m: m.group(0).replace("colour", "color")),
    (re.compile(r"gray\w*"), lambda m: m.group(0).replace("gray", "grey")),
    (re.compile(r"center(ed|ing)"), lambda m: "centr" + m.group(1)),
    (re.compile(r"center(s|line|lines)?"), lambda m: "centre" + (m.group(1) or "")),
    (re.compile(r"behavior\w*"), lambda m: m.group(0).replace("behavior", "behaviour")),
    (re.compile(r"neighbor\w*"), lambda m: m.group(0).replace("neighbor", "neighbour")),
    (re.compile(r"favor(s|ed|ing|ite|ites|able)?"), lambda m: "favour" + (m.group(1) or "")),
    (re.compile(r"honor(s|ed|ing)?"), lambda m: "honour" + (m.group(1) or "")),
    (re.compile(r"(cancel|label)(ed|ing)"), lambda m: m.group(1) + "l" + m.group(2)),
    (
        re.compile(rf"({IZE})is(e|es|ed|ing|er|ers|ation|ations)"),
        lambda m: m.group(1) + "iz" + m.group(2),
    ),
)


def parse_args(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("files", nargs="*", type=Path, help="files to check, every line")
    parser.add_argument(
        "--all", action="store_true", help="every file of src/, tests/ and tools/"
    )
    parser.add_argument(
        "--base",
        help="what the branch is compared with (default: its merge base with master)",
    )
    parser.add_argument(
        "--rule",
        action="append",
        choices=sorted(RULES),
        metavar="RULE",
        help="only this rule; can be given more than once",
    )
    parser.add_argument("--list-rules", action="store_true", help="say what is checked")
    parser.add_argument(
        "--github",
        action="store_true",
        help="also print the findings as GitHub Actions annotations",
    )
    return parser.parse_args(argv)


# --- Finding the comments -------------------------------------------------------------


def comments_of(text):
    """Every comment of C++ source `text`, in order. String and character literals are
    stepped over, raw strings too, so a `//` inside one isn't taken for a comment."""
    found = []
    position, length, line, line_start = 0, len(text), 1, 0
    while position < length:
        char = text[position]
        if char == "\n":
            line += 1
            position += 1
            line_start = position
        elif char == '"':
            end = _string_end(text, position)
            line += text.count("\n", position, end)
            if "\n" in text[position:end]:
                line_start = text.rfind("\n", 0, end) + 1
            position = end
        elif char == "'":
            position = _character_end(text, position)
        elif text.startswith("//", position):
            end = text.find("\n", position)
            end = length if end < 0 else end
            trailing = text[line_start:position].strip() != ""
            found.append(
                Comment(line, position - line_start, text[position:end], False, trailing, False)
            )
            position = end
        elif text.startswith("/*", position):
            close = text.find("*/", position + 2)
            end = length if close < 0 else close + 2
            line_end = text.find("\n", end)
            rest = text[end : length if line_end < 0 else line_end]
            trailing = text[line_start:position].strip() != ""
            found.append(
                Comment(
                    line,
                    position - line_start,
                    text[position:end],
                    True,
                    trailing,
                    rest.strip() != "",
                )
            )
            line += text.count("\n", position, end)
            if "\n" in text[position:end]:
                line_start = text.rfind("\n", 0, end) + 1
            position = end
        else:
            position += 1
    return found


def _string_end(text, quote):
    """The position after the string literal whose opening quote is at `quote`."""
    raw = re.search(r"(?<![A-Za-z0-9_])(?:u8|[uUL])?R$", text[max(0, quote - 4) : quote])
    if raw:
        opening = re.match(r'"([^()\\\s]{0,16})\(', text[quote : quote + 18])
        if opening:
            close = text.find(")" + opening.group(1) + '"', quote)
            return len(text) if close < 0 else close + len(opening.group(1)) + 2
    position = quote + 1
    while position < len(text) and text[position] not in '"\n':
        position += 2 if text[position] == "\\" else 1
    return min(position + 1, len(text))


def _character_end(text, quote):
    """The position after the character literal at `quote`, or after the quote alone
    where it separates digits (1'000'000)."""
    literal = re.match(r"'(\\[^\n]*?|[^'\\\n])'", text[quote : quote + 12])
    separator = quote and text[quote - 1].isalnum() and text[quote + 1 : quote + 2].isalnum()
    if separator and not (literal and len(literal.group(0)) == 3 and not text[quote - 1].isdigit()):
        return quote + 1
    return quote + (len(literal.group(0)) if literal else 1)


def groups_of(comments):
    """The `//` comments as a reader sees them: runs of own-line comments on consecutive
    lines, and each trailing comment with the lines that carry it on below, at its column.
    Each group is (trailing, [comments])."""
    groups = []
    for comment in comments:
        if comment.is_block:
            continue
        last = groups[-1] if groups else None
        follows = last and last[1][-1].line + 1 == comment.line and not comment.trailing
        if follows and (not last[0] or last[1][-1].column == comment.column):
            last[1].append(comment)
        else:
            groups.append((comment.trailing, [comment]))
    return groups


# --- The rules ------------------------------------------------------------------------


def check(text, doc_paths=None):
    """The findings in C++ source `text`, by line. `doc_paths` has the pages of docs/ for the
    doc-ref rule: each one's path, by its name."""
    doc_paths = doc_paths or {}
    lines = text.split("\n")
    comments = _switched_on(comments_of(text))
    findings = []

    def find(comment, rule, offset=0, detail=None, first=None, last=None):
        message = RULES[rule] if detail is None else f"{detail}: {RULES[rule]}"
        findings.append(
            Finding(
                comment.line,
                comment.column + offset + 1,
                rule,
                message,
                first or comment.line,
                last or comment.line + comment.text.count("\n"),
            )
        )

    for comment in comments:
        body = comment.text[2:]
        if comment.is_block:
            alone = not comment.trailing and not comment.followed
            if "\n" in comment.text or alone:
                find(comment, "block")
            if re.match(r"/\*[*!](?!/)", comment.text):
                find(comment, "doxygen")
        else:
            if re.match(r"//[/!]", comment.text):
                find(comment, "doxygen")
            elif body and not body[0].isspace():
                find(comment, "space")
        if DIRECTIVE.match(body):
            continue
        tag = DOXYGEN_TAG.match(body)
        if tag:
            find(comment, "doxygen", 2 + tag.start(1), tag.group(1))
        for match in MARKER.finditer(body):
            find(comment, "marker", 2 + match.start(), match.group(0))
        match = MIS_ENCODED.search(body)
        if match:
            find(comment, "encoding", 2 + match.start(), repr(match.group(0)))
        # A mis-encoded character can hold an em dash: that one is the encoding's finding.
        elif EM_DASH in body:
            find(comment, "dash", 2 + body.index(EM_DASH))
        for match in DOC_NAME.finditer(body):
            if match.group(1) in doc_paths:
                find(comment, "doc-ref", 2 + match.start(), doc_paths[match.group(1)])
        for match in DOC_PATH.finditer(body):
            page = doc_paths.get(match.group(2))
            if page and page != match.group(0) and match.group(1) != DOC_GUIDES:
                find(comment, "doc-ref", 2 + match.start(), page)
        if not comment.is_block and BANNER_START.match(body) and not BANNER.match(body):
            find(comment, "banner")
        for offset, word, better in misspelled(body):
            find(comment, "spelling", 2 + offset, f"`{word}` is `{better}`")
        if not comment.is_block and not comment.trailing and not BANNER_START.match(body):
            width = len(lines[comment.line - 1].rstrip())
            unbreakable = max((len(word) for word in body.split()), default=0)
            if width > WIDTH and unbreakable < 50 and not LAID_OUT.match(body):
                find(comment, "width", detail=f"{width} columns")

    for trailing, group in groups_of(comments):
        last = next((c for c in reversed(group) if c.text[2:].strip()), None)
        if last is None or DIRECTIVE.match(group[0].text[2:]):
            continue
        body = last.text[2:]
        span = {"first": group[0].line, "last": group[-1].line}
        if trailing:
            closes_namespace = body.lstrip().startswith("namespace")
            if re.search(r"(?<!\.)\.$", body.rstrip()) and not closes_namespace:
                find(last, "trailing", **span)
        elif not (
            DIRECTIVE.match(body)
            # A rule with its title under it: the banner rule has it.
            or any(BANNER_START.match(c.text[2:]) for c in group)
            or LAID_OUT.match(body)
            or not re.search(r"[A-Za-z]", body)
            or SENTENCE_END.search(body.rstrip())
        ):
            find(last, "sentence", **span)

    return sorted(findings)


def _switched_on(comments):
    """The comments outside `// comment-check off` ... `// comment-check on`."""
    kept, on = [], True
    for comment in comments:
        switch = SWITCH.match(comment.text)
        if switch:
            on = switch.group(1) == "on"
        elif on:
            kept.append(comment)
    return kept


def misspelled(body):
    """(offset, word, how it is spelled here) for the words of a comment's text that have
    another spelling in usdcc's comments. Quoted text and names from the code are left as
    they are."""
    prose = QUOTED.sub(lambda quoted: " " * len(quoted.group(0)), body)
    for token in re.finditer(r"\S+", prose):
        if CODE_WORD.search(_without_punctuation(token.group(0))):
            continue
        for word in re.finditer(r"[A-Za-z]+", token.group(0)):
            for pattern, better in SPELLING:
                match = pattern.fullmatch(word.group(0).lower())
                if match:
                    yield token.start() + word.start(), word.group(0), better(match)
                    break


def _without_punctuation(token):
    """`token` without the sentence's punctuation around it: "(centre," is a word, and
    "center()," is still a call."""
    token = token.rstrip(".,;:!?")
    if token.startswith("(") and ")" not in token:
        token = token[1:]
    if token.endswith(")") and "(" not in token:
        token = token[:-1]
    return token.rstrip(".,;:!?")


# --- Which files, and which of their lines --------------------------------------------


def git(*arguments):
    result = subprocess.run(
        ["git", *arguments],
        cwd=REPO,
        check=False,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    return result.stdout if result.returncode == 0 else None


def ignore_patterns():
    file = REPO / IGNORE_FILE
    if not file.is_file():
        return []
    lines = (line.strip() for line in file.read_text(encoding="utf-8").splitlines())
    return [line for line in lines if line and not line.startswith("#")]


def checked(path, ignored):
    """Whether `path` is one of usdcc's own C++ files."""
    try:
        relative = path.resolve().relative_to(REPO)
    except ValueError:
        return False
    name = relative.as_posix()
    return (
        relative.parts[0] in CHECKED_DIRS
        and path.suffix in SUFFIXES
        and path.is_file()
        and not any(fnmatch.fnmatchcase(name, pattern) for pattern in ignored)
    )


def every_file():
    listed = git("ls-files", "--", *CHECKED_DIRS) or ""
    return {REPO / name: None for name in listed.splitlines()}


def changed_lines(base):
    """The files the branch changes, each with the numbers of its added or changed lines,
    or None for a new file: every line."""
    if not base:
        for master in ("origin/master", "master"):
            base = (git("merge-base", "HEAD", master) or "").strip()
            if base:
                break
        else:
            fail("No master to compare with: pass --base, files, or --all.")
    diff = git("diff", "--no-color", "--no-ext-diff", "-U0", "--diff-filter=d", base, "--")
    if diff is None:
        fail(f"'git diff {base}' failed: is --base a commit?")
    changed, current = {}, None
    for line in diff.splitlines():
        if line.startswith("+++ "):
            name = line[4:].strip().strip('"')
            current = changed.setdefault(REPO / name[2:], set()) if name.startswith("b/") else None
        elif line.startswith("@@") and current is not None:
            hunk = re.match(r"@@ -\S+ \+(\d+)(?:,(\d+))?", line)
            start, count = int(hunk.group(1)), int(hunk.group(2) or 1)
            current.update(range(start, start + count))
    untracked = git("ls-files", "--others", "--exclude-standard") or ""
    for name in untracked.splitlines():
        changed[REPO / name] = None
    return changed


def doc_paths():
    """The path of each page of docs/, by its name. A guide can have the name of the page it
    goes with, so the guides aren't in it."""
    pages = (page.relative_to(REPO).as_posix() for page in (REPO / "docs").rglob("*.md"))
    return {
        page.rsplit("/", 1)[1]: page
        for page in pages
        if not page.startswith(DOC_GUIDES) and not page.endswith("/README.md")
    }


# --- Reporting ------------------------------------------------------------------------


def annotation(path, finding):
    """A finding as a GitHub Actions error annotation (workflow commands)."""

    def escape(text, property_value=False):
        text = text.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
        return text.replace(":", "%3A").replace(",", "%2C") if property_value else text

    return (
        f"::error file={escape(path, True)},line={finding.line},col={finding.column},"
        f"title={escape('comments/' + finding.rule, True)}::{escape(finding.message)}"
    )


def main(argv=None):
    args = parse_args(sys.argv[1:] if argv is None else argv)
    if args.list_rules:
        for rule, description in RULES.items():
            print(f"{rule:10} {description}")
        return 0
    if args.files:
        files = {path.resolve(): None for path in args.files}
    elif args.all:
        files = every_file()
    else:
        files = changed_lines(args.base)
    ignored = ignore_patterns()
    files = {path: lines for path, lines in sorted(files.items()) if checked(path, ignored)}
    if not files:
        print("No C++ file to check.")
        return 0

    pages = doc_paths()
    rules = set(args.rule or RULES)
    counts, annotations, files_with = collections.Counter(), [], 0
    for path, lines in files.items():
        text = path.read_text(encoding="utf-8", errors="replace")
        findings = [
            finding
            for finding in check(text, pages)
            if finding.rule in rules
            and (lines is None or not lines.isdisjoint(range(finding.first, finding.last + 1)))
        ]
        files_with += bool(findings)
        name = path.relative_to(REPO).as_posix()
        for finding in findings:
            counts[finding.rule] += 1
            print(f"{name}:{finding.line}:{finding.column}: {finding.message} [{finding.rule}]")
            annotations.append(annotation(name, finding))
    if args.github:
        for line in annotations:
            print(line)
    total = sum(counts.values())
    if not total:
        print(f"{len(files)} file(s) checked: the comments follow docs/COMMENTS.md.")
        return 0
    by_rule = ", ".join(f"{count} {rule}" for rule, count in counts.most_common())
    print(f"{total} finding(s) in {files_with} of {len(files)} file(s) checked: {by_rule}.")
    print("docs/COMMENTS.md says what each rule wants.")
    return 1


if __name__ == "__main__":
    sys.exit(main())
