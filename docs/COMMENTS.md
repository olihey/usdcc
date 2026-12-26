# Comments

*Status: the rules of §3 are checked by `tools/comments.py`, on the lines a pull request
changes (§6). §2, §4 and §5 are guidance: nothing checks them. Last updated: 2026-12-12.*

## 1. The idea

usdcc's comments already read as if one person wrote them. A survey of `src/`, `tests/`
and `tools/` (2026-12-12: about 25,200 comment lines in 1,014 C++ files) found one form
nearly everywhere: `//` only, sentences on their own line, short phrases after code, no
Doxygen, and not one `TODO`. This page writes that form down, and settles the few things
the code did two ways.

The rules describe the code as it is. Nothing was rewritten for them: a comment that
breaks one stays until its lines change, and is brought in line then.

## 2. What a comment says

Not checked. It is the part that matters most, and no script can tell.

- **What the code can't say.** Why it is this way, what a value means, what happens at
  the edges, what must stay true. Not what the next line does.
- **What is, in the present tense.** A comment describes the code as it stands. How it
  got there (what it used to do, what was fixed, which review asked for it) belongs to
  the commit message and `CHANGELOG.md`. So no "now", "currently", "no longer", "new".
- **The thing first.** A comment on a type, a member or a constant opens with what it is:
  "The…", "A…", "What…", "Whether…", "Where…". One on a function says what it does, in
  the third person: "Opens…", "Removes…", "Returns…". Not "Open the file", and not "This
  function opens".
- **No "we" and no "I".** The code does things, or the user does.
- **Plain words.** A statement and its reason are joined by a colon, or are two
  sentences. No "simply", "just", "basically", "in order to".
- **Short.** Most comments are one or two lines. A long one is a sign that the page in
  `docs/` should say it, and the comment should point there.

For example, from `usdcc/usd/stage.h`:

```cpp
// Removes the prim spec at `specPath` from `layer` if it's a plain `over` that says
// nothing, then its parents likewise: what's left when its last opinion goes. It stops
// at a variant, whose emptiness means something, and at anything with content.
void removeEmptyOvers(const PXR_NS::SdfLayerHandle& layer, PXR_NS::SdfPath specPath);
```

Names inside a comment:

| What | How | Example |
|---|---|---|
| A function | with its brackets | `closeStage()`, `StageManager::closeStage()` |
| A parameter, a value, a bit of code | in backticks | `` `specPath` ``, `` `over` `` |
| A string as the code has it | in double quotes | `"points"`, `"face corners"` |
| Something in the app | as the app spells it | File > Send To, Edit > Selection > By Name... |
| A page of the docs | with its folder and section | `docs/done/PEERS.md §5.3` |
| An issue | by number | `#234` |

Once a file has named a page, a bare `§5.4` further down means the same page.

## 3. The form

Checked (§6). The name in the first column is the rule's, as the check prints it.

| Rule | What it wants |
|---|---|
| `block` | A comment is `//`. `/* */` only names an argument or a value inside a line: `removeSpec(path, /*inert=*/true)`. |
| `doxygen` | No `///`, `//!`, `/** */`, `@param`, `\brief`. Parameters are named in the sentence, in backticks. |
| `space` | One space after `//`. |
| `marker` | No `TODO`, `FIXME`, `HACK` or `XXX`. Work left to do is an issue; the comment says what the code does today. |
| `sentence` | A comment on its own line is one or more sentences, and ends with a full stop (or `?`, `!`). |
| `trailing` | A comment after code is a short phrase: no full stop, and usually no capital. A sentence goes on its own line above. |
| `dash` | No em dash. A colon, a comma, brackets or two sentences. |
| `encoding` | No mis-encoded text (`Â§` for `§`): the file went through the wrong encoding once. |
| `doc-ref` | A page of `docs/` is named with the folder it is in: `docs/done/PEERS.md`, not `PEERS.md` or `docs/PEERS.md`. |
| `banner` | A section banner is `// --- Title ---`, the closing dashes as long as you like. No other rules or boxes. |
| `width` | A comment on its own line wraps at 100 columns. |
| `spelling` | British spelling with -ize (grey, centre, behaviour, cancelled; normalize, initialize), and `color`, as USD spells it. |

What the rules leave alone:

- A line of a comment that is an example, a table or a drawing: indented by three or
  more spaces after the `//`, or with its columns spaced out. It needs no full stop and
  may be wider than 100.
- A line that one long word makes too wide (a URL, a path).
- Names from the code and quoted text, for `spelling`: `` `center` ``, `Qt::AlignCenter`
  and `"gray"` stay as the code has them.
- Comments for tools: `// NOLINT(check): why` (`.clang-tidy`), `// clang-format off`,
  the `}  // namespace x` clang-format writes, licence lines.

Two things clang-format already does: two spaces before a trailing `//`, and the
namespace closers. It does not rewrap comments (`ReflowComments: false`): they are
wrapped by hand, as prose.

```cpp
// --- File > Send To -----------------------------------------------------------------

// Elements of one prim that a primvar is over (docs/done/PRIMVAR_VIEWER.md §9.2): some of its
// points, faces, face corners, curves or instances, by index.
struct PrimvarElements {
    PXR_NS::SdfPath prim;
    std::vector<std::size_t> indices;  // sorted, each once
};
```

## 4. Where comments go

Not checked.

- **A header says what it is for, once.** Either under `#pragma once`, before the
  includes, or above its main type. Under `#pragma once` when the header holds several
  things or a whole feature (functions, a few types, a protocol); above the type when
  the header is one class. Not both with the same sentence. Of 391 headers, 12 with a
  type in them do neither: those are the ones to fill in.
- **The small structs after the main type** get a comment when their name and members
  don't already say it.
- **A member or a function in a header** gets a comment for what its signature can't
  say: units, ownership, what an empty value means, which thread, what it does on
  failure.
- **A `.cpp` file** needs no comment at its top: its header has it. Inside, a comment
  goes above the block it explains.
- **A test file** opens with what it tests and the page that describes the feature, and
  each case says the situation it sets up. 221 of the 236 do.
- **No code in comments** that was only switched off. Delete it: git has it.

## 5. Python and CMake

Not checked by `tools/comments.py`. `src/usdcc_assetserver` has Ruff for its form.

- The rules of §2 and §3 hold for `#` comments as they do for `//`.
- A Python file opens with a docstring that says what it is for, and a tool's shows how
  to run it. Docstrings are `"""`, sentences with a full stop, in the third person
  ("Runs…", "Returns…"), with the parameters named in backticks. No `Args:` or
  `Returns:` sections.
- `# noqa: CODE` names the check it silences.

## 6. The check

```
python tools/comments.py                           # the lines this branch changes
python tools/comments.py src/cpp/usd/src/stage.cpp # every comment of a file
python tools/comments.py --all                     # every file of src/, tests/ and tools/
python tools/comments.py --all --rule dash         # one rule only
python tools/comments.py --list-rules
```

- **Without files**, it reports a comment only when the branch added or changed one of
  its lines (committed, staged, unstaged or new), against the merge base with `master`
  or `--base`. So an old comment never fails a pull request that didn't touch it.
- It checks the C++ of `src/`, `tests/` and `tools/`, less what `.clang-format-ignore`
  names (vendored and generated code). It needs only Python: no build, no packages.
- It exits with 1 on any finding. `--github` also prints them as annotations, which
  show beside their lines in a pull request.
- **CI** runs it for a pull request in the `linux` job, with clang-format and clang-tidy
  ([CI.md](CI.md)): a finding fails the job.
- **Switching it off**, for the rare comment that has to break a rule (one that quotes
  a `TODO` from a file format, say):

  ```cpp
  // comment-check off
  // ...
  // comment-check on
  ```

`tests/comment_check_test.py` tests it (the `usdcc_comment_check` test).

What a script could repair was repaired with this page, in 160 files and only inside
comments: 195 spellings (most of them "colour"), 143 page names without `docs/`, 146
banners, and 7 mis-encoded lines in two test files.

What `--all` still finds, all of it in comments written before this page: 357 findings
in 198 of 1,045 files. 158 are `dash`, 144 `width`, 36 `sentence`, 10 `banner` and 9
`trailing`. They need a hand, to reword or rewrap, and go as their lines are touched. The
10 banners are rules with no title under them, in `log_model.cpp`, `presence.cpp`,
`stage_diff.cpp` and `stage_diff_view_panel.cpp`: each wants a title, or to go.
