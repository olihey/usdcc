# USDA View — Plan

Status: **phases 1, 2 and 3 done** (§9; editing since 2026-11-23, §9.4), with the recommended choices in §8, except the big-file limit (§9.2). Since 2026-11-29 it edits files too, Edit as Text for schemas opens there, and it completes as you type (§11, phases 1 to 3). A saved 82 MB layer shows in about 0.1 s (§9.2); one that must be exported takes as long as USD's export. Since 2026-11-22 a big one, after Convert, exports in the background while the panel shows it's busy, and the app stays usable ([PANEL_BUSY.md](../done/PANEL_BUSY.md) §5, §9).

A view panel that shows a stage as USDA text: any layer of it as authored, or the stage
flattened. It has syntax highlighting, and asset paths work as links that open the file in this
panel or a new one. Read-only for now, built so editing can come later (§7). USDA files can run
to hundreds of megabytes, so performance shapes the design (§5).

## 1. What there is today

- **The Script Editor's `CodeEditor`** (usdcc_scripting_ui): a `QPlainTextEdit` with a
  line-number gutter, the current line highlighted, and a `QSyntaxHighlighter` for Python. The
  gutter and current-line code are worth sharing; the highlighter approach isn't, for big files
  (§5).
- **The Layers panel** (docs/done/LAYER_EDITOR.md) lists the layer stack; `layerTree()` gives its
  layers.
- **Opening files:** `StageOpener` opens a stage off the UI thread behind a progress dialog.
  `openStageFile()` is a shared helper.
- **Show in Explorer:** `usdcc::ui::showInFileManager()` (`usdcc/ui/file_manager.h`) opens the
  file manager with a file picked, and `showInFileManagerText()` is the entry's text: Show in
  Explorer on Windows, Show in Finder on macOS, Show in File Manager elsewhere (where the
  folder just opens). Every such entry in the app uses the two, and the docs call it by its
  Windows name. On Windows it asks the shell (`SHOpenFolderAndSelectItems`), not
  `explorer.exe /select,`, which opens Documents for a path with a space in it.

## 2. The panel

A "USDA" view panel type in the registry, on the Stages menu like the others, for its panel's
stage:

```
 ☰  Stage: shot.usda ▾   Show: [shot.usda (root)          ▾]   ◀ ▶   ⟳   🔍
 ───────────────────────────────────────────────────────────────────────────
   1  #usda 1.0
   2  (
   3      defaultPrim = "World"
   4      subLayers = [
   5          @./anim.usda@,                       ← a link
   6          @./set/set.usda@
   7      ]
   8  )
   9
  10  def Xform "World" (
  11      prepend references = @./props/chair.usda@</Chair>
 ...
 ───────────────────────────────────────────────────────────────────────────
  shot.usda · 1,204 lines · 48 KB                         Out of date — Refresh
```

- **Show** picks what's shown:
  - **A layer of the stack**, with the session layer, the root layer and every sublayer, as
    in the Layers panel. It starts on the root layer.
  - **Flattened Layer Stack:** the sublayers merged into one layer, with references and
    payloads kept as arcs (`UsdUtilsFlattenLayerStack()`).
  - **Flattened Stage:** everything composed into one layer (`UsdStage::Flatten()`).
  - **A file opened from a link** (§6), which needn't belong to the stage.
- **The text** is `SdfLayer::ExportToString()`, so a usdc or usdz layer is shown as USDA too.
- **Toolbar:** Back and Forward (link history, §6), Refresh, and Find. The bar under the text
  shows what's shown, its size, and whether it's out of date (§4).
- **Read-only:** select, copy, find (Ctrl+F, with a match count and next/previous), and go to
  line (Ctrl+G). A monospace font, line numbers, and the current line highlighted, as in the
  Script Editor.

## 3. Syntax highlighting

Colours from the Script Editor's palette, so both read alike:

| Token | Example | Colour |
|---|---|---|
| Specifiers, keywords | `def`, `over`, `class`, `prepend`, `uniform`, `custom`, `variantSet` | accent blue |
| Prim types, value types | `Xform`, `float3[]`, `token`, `rel` | light blue |
| Strings, tokens | `"World"`, `"""docs"""` | green |
| Asset paths | `@./chair.usda@` | green, underlined as a link (§6) |
| Prim and target paths | `</World/Chair>` | yellow |
| Numbers | `1.5`, `-2e3` | orange |
| Metadata keys | `defaultPrim`, `kind`, `references` | light grey |
| Comments | `# ...` | grey italic |

- **Context:** only the triple-quoted strings (`"""`) span lines, so a line's colouring needs
  just one bit of context: whether it starts inside such a string.

## 4. Keeping up with edits

- **The view shows a snapshot:** the text is made when it's shown or refreshed. Re-exporting a
  big layer on every edit (a gizmo drag sends dozens a second) would be far too slow.
- **Auto-refresh:** after the shown layer changes, the view refreshes itself 500 ms after the
  last change. This only applies when the panel is visible and the text is under a size limit
  (§8, question 3).
- **Manual refresh:** past the limit, or for Flattened Stage (which composes the whole stage),
  an amber bar under the text says "Out of date" and Refresh (F5) brings it up to date.
- **Position kept:** a refresh keeps the scroll position by line, and by prim when the prim
  index (§6) has it.

## 5. Performance

What makes a big USDA slow in Qt, and what this does instead. The budget is a 100 MB / 2-million
line file: under a second to first paint, smooth scrolling, and no stall while typing in Find.

| Step | The slow way | This plan |
|---|---|---|
| Making the text | Flatten and export on the UI thread, which freezes it | Export a layer on the UI thread (USD's writer is fast, and the layer can't change under it). Flatten (seconds for a big stage) runs behind a busy indicator, with a Cancel that drops the result |
| Building the document | `QTextEdit`, which lays out the whole document | `QPlainTextEdit`, whose layout lays out only the blocks on screen. The text goes in with one `setPlainText()`, with no undo stack (`setUndoRedoEnabled(false)`) |
| Highlighting | `QSyntaxHighlighter`, which highlights every block when the document is set, and that alone takes seconds for millions of lines | Highlight only the blocks on screen as they come into view (`QTextLayout::setFormats()` on each, cached until the text changes). Which lines start inside a `"""` string is found by one fast byte scan in a worker thread; until it's done, lines are coloured as if outside one |
| Links | Find all `@...@` up front | Found per block as it's highlighted; hit-testing is a lookup in that block's ranges |
| Find | Search the whole document on every keystroke | Search from the cursor in a worker thread, after typing pauses (200 ms); the count fills in as it goes |
| Line numbers | A gutter repainting every line | Painting only the visible block range, as `CodeEditor` already does |
| Memory | Keeping the exported `std::string`, the `QString` and the document | Only the document. A 100 MB file is about 200 MB as UTF-16, plus about 50 bytes a line of block overhead |

- **Very long lines:** USD writes a whole array on one line, so a layer with big meshes has lines of millions of
  characters. Shaping and drawing a line takes time for all of it, on screen or not, so a line over 4 KB is laid out
  only near what's visible, which is found by multiplying as the view is monospace. A 23 MB layer in 68 lines took 5.7 s
  to show, and now takes under a second (§9). Colours start from the line's start state at the laid-out part, so
  a string crossing its edge can be coloured wrongly, off screen in practice.
- **Very big files:** past a hard limit (§8, question 2) the panel shows the first part with a
  bar saying so, and "Show All" to load the rest anyway.
- **Measured, not assumed:** a test generates a big layer (many prims, with time samples and
  arrays) and times export, document build and first paint, so a regression shows. Phase 1 ends
  with those numbers in this file.
- **Fallback:** if `QPlainTextEdit` can't meet the budget, the view moves to a custom
  scroll-area view that paints lines straight from a UTF-8 buffer and a line-offset index. It
  sits behind the same panel API, so nothing else changes, but it costs selection, find and
  later editing written by hand. That's why it isn't the first choice.

### 5.1 Only on screen, and asking first for big files

Added 2026-11-12, after a 1.95 GB usdc (two meshes, 14M faces) hung the app for over a minute once
the viewport had drawn it: a USDA panel in a tab behind the viewport converted its root layer.
`ExportToString()` took 77 s and made 2.15 GB of text in 112 lines, so "USD's writer is fast" above
holds for text-sized layers, not for big binary ones.

- **Only on screen.** A new stage or source while the view is hidden (a panel's tab behind another,
  a panel not shown yet) makes nothing: the old text goes and the view is marked pending
  (`UsdaView::isRefreshPending()`). It makes its text when it's shown, in its `showEvent()`. A
  session's scroll position waits for that text (`scrollToLine()`). Edits while hidden already
  waited (the auto-refresh only runs while visible).
- **Asking first.** When the text would be converted rather than read from a text file, and the file
  it comes from is `kAskBeforeExportBytes` (64 MB) or more on disk, the view converts nothing. A bar
  says what and how big ("lion_statue_hq.usd is a 1.82 GB binary file. Converting it to text can take
  minutes, and the app waits meanwhile.") with **Convert**, the text stays empty, and the status line
  says "not converted". The flattened views count the sizes of the stage's layer stack. Convert holds
  for that source on that stage; another source or stage asks again. A text file is read as it is,
  whatever its size, and never asks. The Show USDA dialog asks the same way.
- Tests: `usda_view_waits_while_hidden`, `usda_view_asks_before_converting`. In the app with the
  1.95 GB file: the panel opened with the bar, and no stall.

## 6. Links

- **What's a link:**
  - Every asset path in the text, `@./props/chair.usda@` (and `@@@...@@@`): in sublayers,
    references, payloads and asset-valued attributes.
  - It's resolved like the composition arcs (`compositionArcs()`): relative to the layer it's
    written in, through the asset resolver.
  - In a flattened view, relative to the layer it came from where USD kept that, else as
    written.
- **On hover:** underlined, with a pointing-hand cursor, and a tooltip giving the resolved path
  or "Not found" (red).
- **Opening:**
  - **Click:** opens the file in this panel, and Back returns to where you were (and to that
    scroll position).
  - **Ctrl+click or middle-click:** opens it in a new USDA panel next to this one.
  - **Right-click on a link:** Open Here, Open in New Panel, then the asset path block (Open as
    Stage, Show USDA, Show Prims, Show in Explorer, Copy Path, Copy Resolved Path, then plugins'
    commands).
  - **A file that isn't a layer** (a texture, ...): click opens it with the system's app
    (`QDesktopServices`).
- **A linked file** is shown with `SdfLayer::FindOrOpen()`: the same layer the stage uses if
  it's open, else opened for reading. Its own links work the same way.
- **Prim paths** (`</World/Chair>`): a click selects that prim when it's in the panel's
  stage, so the Outliner and the Attribute Editor follow.
- **Follow selection** (an option): selecting a prim elsewhere scrolls to its `def`/`over` in
  the shown layer. This needs a prim index, a map from prim path to line, built by the same
  background scan that tracks `"""` strings: it follows the nesting of `def`, `over`, `class`
  and `variantSet` blocks by their braces.

## 7. Built for editing later

Written before phase 3 (§9.4 has it as built):

- **The source of truth stays the layer.** An edit would be "Apply": `SdfLayer::ImportFromString()`
  into the layer. USD applies that spec by spec, through the undo recorder, as it does for Reload
  (docs/done/LAYER_EDITOR.md §5), so Apply would be one undo step. A parse error would be shown at its
  line and leave the layer untouched.
- **`QPlainTextEdit`** is already an editor; read-only is one flag. The viewport highlighter
  re-highlights an edited block, and the background scan reruns from the edited line on.
- **Editing would be for layers only.** A flattened view stays read-only, since there's no layer
  to apply it to.
- **Links:** with editing, a click must place the cursor, so links would move to Ctrl+click
  (§8, question 4).

## 8. Decisions to make

1. **The text widget?** Recommended: **`QPlainTextEdit` with viewport highlighting** (§5),
   measured against the budget in phase 1, with the custom view as the fallback. It gives
   selection, find, copy and later editing for free.
2. **Very big files?** Recommended: **show the first 50 MB** (about 1 million lines) with "Show
   All", past which the panel warns that it may be slow. The alternative, always everything,
   risks a long freeze on a multi-gigabyte flatten.
3. **Auto-refresh limit?** Recommended: **auto-refresh layers up to 5 MB**, debounced 500 ms;
   bigger ones and Flattened Stage refresh by hand. Refreshing everything automatically is
   simple but stalls during drags on big layers.
4. **Opening a link: click or Ctrl+click?** Recommended: **click** while the view is
   read-only, since it's what a link does. It moves to Ctrl+click if editing comes (§7). The
   other choice, Ctrl+click from the start, needs no change later but is less discoverable.
5. **Panel name?** Recommended: **"USDA"** in the Stages menu.

## 9. Phases

Phase 1 as built:

- **Pieces:**
  - `UsdaViewPanel` ("USDA" on the Stages menu).
  - `usdcc::ui::TextView`: the gutter and current line, moved out of `CodeEditor`, which now
    builds on it.
  - `usda::tokenize()` and `usda::lineStates()`, which share one scanner so they agree about
    strings.
  - First `UsdaHighlighter` on a `QPlainTextEdit`; since §9.2, `usdcc::ui::LineView`.
- **Differences from the plan:**
  - The `"""` scan runs on the UI thread, not in a worker: it takes 42 ms for 82 MB, too little
    to be worth a thread.
  - The find count runs on the UI thread too, 20,000 lines per event-loop turn, so typing stays
    smooth.
  - Flattened Stage runs on the UI thread with a wait cursor and no Cancel. USD can't flatten a
    stage that may be edited meanwhile, and a flatten can't be stopped once started, so a worker
    thread and Cancel would buy nothing safe.

### 9.1 Measured, first build

The first build was on `QPlainTextEdit`, and these rows are its numbers. The 82 MB row was in
fact the first 50 MB, the old limit (1.28 M of its 2.09 M lines). §9.2 has the numbers since.

From `usda_view_benchmark` (`USDCC_BENCH=1 usdcc_ui_tests usda_view_benchmark`), RelWithDebInfo,
offscreen, a generated layer of meshes with arrays and references:

| Size | Export (USD) | `"""` scan | Document (Qt) | To first paint | Scrolling |
|---|---|---|---|---|---|
| 8.2 MB, 128 K lines | 0.35 s | — | 0.88 s | **1.2 s** | — |
| 82 MB, 1.28 M lines | 3.3 s | 0.04 s | 5.0 s | **8.3 s** | 50 jumps through the file in 0.33 s |

- **Highlighting** isn't the problem any more. Colouring on screen only works: scrolling stays
  fast, and fewer than 20,000 lines get coloured.
- **The document:** `QPlainTextEdit::setPlainText()` costs about 4 µs a line, which makes
  `QPlainTextEdit` the biggest cost, as §5 feared.
- **The export:** USD's `ExportToString()` is the second biggest. Copying the layer to export it
  in a worker thread costs more than the export itself (5.4 s for 82 MB), so that's out.
- **Next step (to decide):** two changes would bring an 82 MB file well under a second:
  1. **The custom view of §5's fallback.** Lines are painted straight from the UTF-8 text and a
     line-offset index, built by the same scan as the line states. That cuts the 5.0 s to tens
     of milliseconds. It needs its own selection, copy, find and cursor, and for editing later it
     would hand over to `QPlainTextEdit` for files small enough.
  2. **Read a saved `.usda` file as it is on disk** instead of exporting it, when the layer has
     no unsaved changes: a file read takes about 0.1 s against the export's 3.3 s. Shown as the
     file is, comments and formatting included. A layer with unsaved changes, a usdc layer and
     the flattened views still export.

### 9.2 Both done

- **`usdcc::ui::LineView`** (usdcc_ui) replaced `QPlainTextEdit` in the USDA view. It's a
  `QAbstractScrollArea` that keeps the text as one UTF-8 string with a `memchr`-built index of
  line starts:
  - Only the lines on screen are decoded and laid out, each its own `QTextLayout` with the USDA
    formats, cached up to 4,000 lines.
  - It does its own gutter, current line, caret, mouse and keyboard selection (Shift, double-click
    a word), Copy, Select All, `find()` (ASCII case-insensitive, wrapping) and `countMatches()`.
  - Positions are a line and a UTF-16 column, so non-ASCII text selects correctly.
  - `TextView` (`QPlainTextEdit`) stays for the Script Editor, and for editing here later.
- **A saved text layer is read from its file:** a layer with a real path, no unsaved changes,
  and a file that starts with `#usda` (so a text `.usd` counts too). The status bar says "as
  saved", and comments and formatting show as written. Everything else is exported as before.
- **The big-file limit** is now 1 GB rather than 50 MB (§8, question 2). Showing a big file costs
  only memory now (the text, plus 8 bytes a line for the index), not seconds.
- **The find count** is one pass over the UTF-8 text, no longer spread over event-loop turns.

| Size | Making the text | `"""` scan | View | To first paint |
|---|---|---|---|---|
| 82 MB, 2.09 M lines, **saved** (read from the file) | 0.02 s | 0.08 s | 0.01 s | **0.12 s** |
| 82 MB, 2.09 M lines, unsaved (exported) | 3.1 s | 0.08 s | 0.01 s | **3.2 s** |
| 8.2 MB, unsaved (exported) | 0.31 s | — | 0.03 s | **0.35 s** |

- **Other timings:** counting 101,111 matches in the 82 MB file takes 57 ms; 50 jumps through it
  take 0.17 s.
- **What's left is USD's export** of a layer with unsaved changes (or of a flattened view). It
  can't run on another thread while the stage may change, and copying the layer first costs more
  than the export itself.

### 9.3 Phase 2 as built

- **`LineView` links**, kept generic:
  - The panel's link finder says where a line's links are (asset paths and prim paths, from
    `usda::tokenize()`). It's asked when a line is laid out, so only for lines on screen, and
    the links are cached with the layout.
  - Over a link: a pointing hand and a tooltip. A click opens it; a drag from it still
    selects. Middle-click and right-click work on links too (`linkActivated`,
    `linkMenuRequested`).
- **Asset paths:**
  - Resolved against the layer shown, the linked file's layer, or (for the flattened views
    and in-memory layers) the root layer. A layer that's open already counts as found, as in
    `compositionArcs()`.
  - A click opens the file here as a new Show entry, "<file> (linked)". A sublayer of the stack
    opens as that layer instead, so Show names it.
  - Ctrl+click or middle-click opens it in a new USDA panel, from the registry, docked next to
    this one (`UsdaViewPanel::setNewPanelHandler()`, set in `main.cpp`).
  - A file USD has no format for opens in the system's app. A missing one says "Not found" in
    the status bar.
  - A linked file's layer is held while it's shown (`SdfLayer::FindOrOpen()`), and read from
    disk when it's saved text.
- **Back / Forward** (◀ ▶, Alt+Left/Right) return to each place with its scroll position. A stage
  switch clears the history.
- **Prim paths:**
  - A click selects the prim when it's in the panel's stage. A variant selection or a
    property in the path is dropped first.
  - Not in a linked file, whose paths aren't the stage's.
- **The link menu:**
  - Asset paths: Open Here, Open in New Panel, then the block every menu of an asset path has
    (Open as Stage, Show USDA, Show Prims, Show in Explorer, Copy Path, Copy Resolved Path, then
    plugins' commands: [ASSET_PATH_ACTIONS.md](../done/ASSET_PATH_ACTIONS.md) §5.4).
  - Prim paths: Select Prim and Copy Path.
- **Follow Selection** (options menu, off by default, saved):
  - Selecting a prim scrolls to its `def`/`over`/`class` and puts the cursor there.
  - The prim index (`usda::primLines()`) is built when it's first needed after a refresh:
    0.3 s for the 82 MB file's 190,000 prims.
  - Prims inside variants are found by their path without the variant selection.

### 9.4 Phase 3 as built

- **Edit** (a checkable toolbar button, since §11.7 **Edit Text** / **Apply**, in the USDA panel only; the Show USDA dialog stays
  read-only) swaps the read-only `LineView` for a `usdcc::ui::TextView` (`QPlainTextEdit`) with
  the same USDA colours (`UsdaHighlighter`, a `QSyntaxHighlighter` over `usda::tokenize()`
  that carries `"""` strings from block to block). The text is the layer as USD writes it
  (`ExportToString()`), so what Apply reads back matches; a file's own comments and formatting
  aren't kept, as with any save from USD.
- **What can be edited:** one of the stack's layers or a linked file's layer, when USD allows it
  (`PermissionToEdit()`) and its text is under 32 MB (`kEditLimitBytes`), past which
  `QPlainTextEdit` gets slow (§9.1). A flattened view can't: it has no layer to write to. The
  button's tooltip says why when it's off.
- **The edit bar** under the editor: Apply (Ctrl+Return), Revert, Done, and a line that says
  what's going on:
  - **Apply** parses the text into an anonymous layer first. A parse error leaves the real layer
    untouched, says "Not applied: line N: …" and puts the cursor on that line (Sdf reports
    `<file>:<line>:<column>:`). Otherwise `SdfLayer::ImportFromString()` writes it through
    `UndoManager::apply()`, so Apply is **one undo step** ("Edit <layer> as Text") on the
    stage's undo stack, and Edit > Undo takes it back.
  - **A change from elsewhere** while editing (the Attribute Editor, an undo, Python) isn't
    merged in: the bar warns that Apply replaces it and Revert shows it.
  - **Revert** goes back to what the layer says now; **Done** returns to the read-only view and
    asks first if there are edits not applied. Switching stage or Show stops editing the same
    way.
- **Links** stay in the read-only view; while editing, a click places the cursor (§8,
  question 4). Show and Back/Forward are off until Done.

| Phase | Work | Tests |
|---|---|---|
| **1. Show it fast** *(done, §9.2)* | `UsdaViewPanel` (Show menu: the stack's layers, Flattened Layer Stack, Flattened Stage); a read-only text view sharing `CodeEditor`'s gutter and current line (moved to usdcc_ui); the viewport highlighter with the background `"""` scan; Find and Go to Line; refresh (auto under the limit, else the Out of date bar, keeping the position); Flattened Stage off the UI thread with Cancel; the big-file limit | Highlighting of each token kind, including a `"""` string across lines; only visible blocks highlighted; the three Show modes' text; refresh after an edit; a generated 100 MB layer within the budget (times written to this file) |
| **2. Links** *(done, §9.3)* | Link hit-testing and hover; click, Ctrl/middle-click, the link menu; Back/Forward with scroll positions; non-layer files opened by the system; prim-path clicks selecting; Follow Selection with the prim index | Resolving relative links per layer; a missing file's link; history; the prim index (nested prims, variants); a prim-path click selecting |
| **3. Editing** *(done, §9.4)* | Editable layers with Apply and Revert, parse errors at their line, Apply as one undo step | Apply and undo; a parse error leaves the layer untouched |

## 10. Show USDA: a preview dialog

Status: **done** (§10.7), with the recommended choices in §10.6.

Everywhere the app offers **Open as Stage**, a **Show USDA** below it previews the file as USDA
text in a dialog. It's for a quick look, not for keeping around: no dock panel, nothing added to
the app's stages, and everything gone when the dialog closes. The dialog loads the file into a
stage of its own, and has everything the USDA panel has, because both are built from one shared
widget.

### 10.1 The two pieces

- **`UsdaView`** (new, a `QWidget`): everything in `UsdaViewPanel` today except being a dock
  panel. That's the Show menu, Back/Forward, Refresh, the `LineView` with highlighting and links,
  Find, Go to Line, the Out of date and size bars, and the status line. It shows a `StageRefPtr`
  it's given and knows nothing about docking.
- **Two thin hosts:**
  - `UsdaViewPanel`: a `ViewPanel` around a `UsdaView`, on an app stage, as today.
  - `UsdaPreviewDialog`: a `QDialog` around a `UsdaView`, on its own stage, with **Open as
    Stage** and **Close** buttons.

What differs by host is small, so `UsdaView` asks its host through a few callbacks:

| | Panel | Dialog |
|---|---|---|
| Ctrl+click or middle-click a link | a new USDA panel | a new preview dialog |
| Click a prim path | selects the prim in the app | jumps to its `def` in the text (nothing else shows this stage) |
| Follow Selection | in the options menu | not offered (no selection to follow) |

Moving the code makes this mostly a refactor: the panel's existing tests must keep passing
unchanged, which is the check that nothing was lost.

### 10.2 The dialog's stage

- **Private:** `StageManager` never hears of it. The dialog makes a `Stage` directly around a
  `UsdStage` of its own, so it isn't in the Stages menu, panels' dropdowns, the current stage, the
  undo history or the close-with-unsaved-layers question.
- **`Stage` needs one change:** its constructor assumes a stage in `UsdUtilsStageCache`. Without
  one, `cacheId()` is simply invalid. `UndoManager` and the Python bindings read it, but a preview
  never reaches them: it makes no edits, and they only list the stages `StageManager` has.
- **Separate from an open stage of the same file:** `UsdStage::Open()` outside a cache context
  makes a new stage every time, with its own session layer and mute state. So `StageManager`'s
  "same file, same stage" doesn't apply, and nothing the preview does affects the app's stage.
- **Layers are shared:** USD has one `SdfLayer` per file. So a file with unsaved edits in the app
  previews with those edits, and if the app edits it while a preview is open, the preview's
  normal change notices mark it out of date or refresh it. The preview is read-only and
  never changes a layer.
- **On close:** the dialog deletes itself and lets go of the stage. USD frees any layer nothing
  else uses.

### 10.3 Keeping it instant

A stage is slower than reading a file: it parses the layer and everything it references. On the
82 MB test file (§10.8), the text shows in about 0.3 s and the stage takes about 25 s. A preview
shouldn't wait for that, so it comes in two steps:

1. **At once, the file's text.** The dialog opens showing the file itself.
   - A text file that no stage has open has no unsaved edits, so it's read from disk without
     parsing it.
   - An open layer with unsaved edits, or a usdc or usdz file, is exported as today, which
     for a binary file means opening that layer first.
2. **Behind it, the stage**, on a worker thread with `StageManager::loadUsdStage()`, as
   `StageOpener` does.
   - Meanwhile Show lists just the file and says "Loading stage...", and text, Find and links
     work.
   - When it's ready, Show fills in the layer stack and the flattened views.
   - If it fails (a broken file), the text stays if there is any, and the status line gives
     the error.
   - Closing the dialog first just drops the result when the thread finishes; USD can't stop an
     open midway. The thread owns what it needs, so the dialog can go at any time.

**Payloads:** the stage opens with none loaded, so a preview stays cheap (`loadUsdStage()` gets a
load-set argument). Flattened Stage then leaves payloads out, and the status line says so, with
**Load Payloads** in the options menu to load them and flatten again (§10.6, question 2).

### 10.4 The dialog

```
 Show USDA - chair.usda                                                   ✕
 ───────────────────────────────────────────────────────────────────────────
  ☰  Show: [chair.usda (root)        ▾]   ◀ ▶   ⟳
 ───────────────────────────────────────────────────────────────────────────
    1  #usda 1.0
    2  def Xform "Chair" (
    3      references = @./leg.usda@</Leg>      ← a link
   ...
 ───────────────────────────────────────────────────────────────────────────
  chair.usda · 1,204 lines · 48 KB · as saved
                                              [Open as Stage]  [Close]
```

- **Not modal** (§10.6, question 1): the app stays usable, so a preview can sit beside the
  viewport while you read it. It has its own window, stays over the main window, and closes with
  it.
- **Esc** closes the Find bar if it's open, else the dialog.
- **Size:** 800 x 700 the first time; the last size is remembered.
- **One per file:** Show USDA on a file already previewed brings that dialog forward.
- **Open as Stage** opens the file through the usual `openStageFile()` and closes the dialog.
- **Links:**
  - A click opens the file in this dialog, with Back and Forward, as a "(linked)" entry in
    Show, as in the panel. It doesn't compose that file.
  - Ctrl+click, a middle-click or the link menu's **Show USDA** opens a new dialog with that
    file's own stage.

### 10.5 Where Show USDA goes

One helper next to `openStageFile()`, `showUsdaPreview(path, parent)`, below each Open as Stage:

| Where | Today | Notes |
|---|---|---|
| Outliner > Composition > an arc | The asset path block (Open as Stage, Show USDA, ... Copy Path) | |
| Attribute Editor > an arc's ⋮ menu | Remove, Open as Stage, Show in Explorer | |
| Dependencies panel, right-click | Select Prims Using It, Open as Stage, Reveal, Copy | Not for an asset attribute's file, such as a texture |
| Layers panel, right-click | Set as Edit Target, ..., Open as Stage | Also for in-memory layers, which Open as Stage can't open |
| USDA view, an asset link's menu | Open Here, Open in New Panel, Open as Stage | Both hosts; the dialog leaves out Open in New Panel, since its Show USDA is that |
| File > Preview | Open Stage... | **Show USDA...**, with a file dialog |

Disabled where Open as Stage is for a missing file, and for files USD has no format for.

### 10.6 Decisions to make

1. **Modal or not?** Recommended: **not modal**. It lets you compare the text with the viewport
   and open several previews. A modal dialog would be simpler (nothing can edit a shared layer
   meanwhile) but blocks the whole app for what's meant to be a quick look.
2. **Payloads?** Recommended: **not loaded**, with Load Payloads in the options menu. Loading them
   all could take as long as opening the real scene, for a preview that usually only needs the
   file's own text.
3. **A prim path click in the dialog?** Recommended: **jump to its `def`** in the text, using the
   prim index. The alternative, doing nothing, wastes a link, and selecting in the app would mean
   the wrong stage.
4. **Show USDA on a file already previewed?** Recommended: **bring that dialog forward**. The
   alternative, always a new one, piles up windows.

### 10.7 Phases

| Phase | Work | Tests |
|---|---|---|
| **1. Share the view** *(done)* | Move everything into `UsdaView`, with the host callbacks; `UsdaViewPanel` becomes a thin host. No change in behaviour | The existing USDA panel tests pass as they are; `UsdaView` runs without a dock manager |
| **2. The preview dialog** *(done)* | `UsdaPreviewDialog` and `showUsdaPreview()`: a private `Stage`, the text at once, the stage behind it on a worker thread, Load Payloads, one dialog per file, Open as Stage, the remembered size | Previewing opens no app stage (`StageManager` and the current stage unchanged); text shows before the stage is ready, and Show fills in after; a broken file; closing during a load; a prim path jumps to its `def`; a shared layer's edit reaches the preview; an open stage of the same file is untouched |
| **3. Everywhere** *(done)* | Show USDA in the Outliner's Composition submenu, the Attribute Editor's arc menu, the Dependencies and Layers panels, the USDA link menu, and File > Preview > Show USDA... | Each menu has Show USDA below Open as Stage, enabled as it should be |

### 10.8 As built

- **Shared:** `UsdaView` (usdcc_usd_ui) holds what `UsdaViewPanel` used to. The panel is now about
  90 lines around it, plus Follow Selection. Its tests passed unchanged through the move, apart
  from the link menu gaining Show USDA.
- **A file with no layer:** a File source now reads a text file no layer has open without parsing
  it, and resolves its links with `ArResolver::CreateIdentifier()` against the file. So following
  a link in the USDA panel got faster too.
- **Measured** on the generated 82 MB file, not open anywhere: **the text in 0.26 s, the stage,
  without payloads, after 25.5 s** (its 190,000 references don't exist, so each is a failed
  lookup, and a real file may differ).
- **Known limits:**
  - A usdc or usdz file has to be opened and exported for its text, on the UI thread, before the
    dialog shows. Text files don't.
  - The stage loads on a worker thread, as `StageOpener` does, and shares layers with the app's
    stages. Editing a layer the load is reading at that moment is the same race opening a stage
    has today, more reachable here since the dialog isn't modal and the app stays usable.
  - Missing references in a previewed file send USD's warnings to the Log panel, as opening
    it would.

## 11. Editing files and schemas, and completion

Status: **phases 1 to 3 done** (2026-11-29, §11.7), with the recommended choices in §11.5. Phase 4 is still to do.

Editing in the USDA panel exists (§9.4), but only for a layer a stage uses: Apply writes the
layer in memory, and nothing saves it. The Schema Editor's **Edit as Text** still opens
`schema.usda` in the Script Editor, a Python editor with no USDA colours, no parse check and no
idea what a prim type is. This section makes the USDA panel an editor for files too, sends Edit
as Text there, and adds completion while editing.

### 11.1 What's missing today

- **A file isn't saved.** A File source's layer comes from `SdfLayer::FindOrOpen()`; Apply's
  `ImportFromString()` changes it in memory only. For a file no stage uses (a schema library's
  `schema.usda`), nothing ever writes it, and nothing shows it's unsaved.
- **The file can change under it.** The Schema Editor writes `schema.usda` with
  `SdfLayer::Export()` from a layer of its own (`OpenAsAnonymous()`), so the panel's held layer
  goes stale and the panel doesn't know.
- **Edit starts from an export.** `startEditing()` puts in `ExportToString()`, so a file's own
  comments and layout go on Apply.
- **Closing the panel drops unapplied edits** without asking (Done asks; the panel's close
  doesn't).
- **No completion anywhere in the app's editors**: the Script Editor leaves it to VS Code
  (EDITORS.md); `QCompleter` is used only on line edits.

### 11.2 Editing a file

What changes for a **File source that no stage of the app uses** (a stage's layer, and a linked
file a stage uses, stay as in §9.4):

- **The text is the file**, as it is on disk, comments and layout included, when it's a text file
  with no unsaved changes in USD. A usdc file still edits as its export.
- **Apply saves.** The edit bar says **Save** (Ctrl+S, and Ctrl+Return as before):
  1. Parse into an anonymous layer, as Apply does now; an error stops it at its line.
  2. Write the text to the file as typed, atomically (`QSaveFile`), so the file is what was
     edited and a crash can't leave half of it.
  3. If USD has the layer open (the panel's held one, or anyone's), `Reload()` it, so it agrees.
- **Undo** is the editor's own (Ctrl+Z in the text). No stage's undo stack has it, as with the
  Schema Editor's form (SCHEMAS.md §5.2).
- **Changes on disk** are watched (`QFileSystemWatcher`) while a File source is shown:
  - Read-only: the text refreshes, keeping the position, as auto-refresh does.
  - Editing, with no edits yet: the editor takes the new text.
  - Editing, with edits: the bar warns, as for a layer changed elsewhere: "schema.usda changed on
    disk: Save replaces that change, Revert shows it". The panel's own Save is known by the file's
    time and size, as the Schema Editor knows its own.
- **Closing** a panel (or a dialog) with unsaved edits asks Save / Discard / Cancel. Switching
  stage or Show already asks.

### 11.3 Edit as Text from the Schema Editor

- `SchemaEditorHooks::editText` (main.cpp) opens a **USDA panel** instead of the Script Editor:
  - one that already shows that file, raised; else a new one from the panel registry, docked as
    a tab next to the Schemas panel;
  - with the file as its Show source, **in Edit at once**, the cursor on the class chosen in the
    form (`scrollToPrim(/<ClassName>)`).
- The panel is on the current stage, as any USDA panel. The file isn't part of it, so Show lists it
  as "schema.usda (linked)" and prim-path clicks stay in the file (§9.3).
- **The round trip** needs nothing new in the Schema Editor: its watcher already reloads the form
  when the file changes and the form has no edits (SCHEMAS.md §5.2), and says so when it has.
  Edit as Text already saves the form first.
- **Schema checks while typing (later, §11.6 phase 4):** a host hook,
  `Host::checkText(text) -> [{line, message, severity}]`, that the Schema Editor fills with its
  §5.4 checks, shown in the edit bar and as marks in the gutter, so an error shows before Save.
- The **Script Editor** keeps the other `editText`-style hooks (validation rules are Python).

### 11.4 Completion

A popup under the cursor while editing, in the USDA editor only for now, built so the Script
Editor could use it later.

**The widget** (usdcc_ui, generic):

- `usdcc::ui::TextCompleter`, attached to a `TextView`: a popup list (a `QListView` on a small
  model, not `QCompleter`, which wants one word list) with each item's text, kind (an icon or a
  short tag: type, prim type, API, property, metadata, token, path, file) and a detail on the right
  (an attribute's type, "from UsdGeomMesh").
- It asks a **provider**, `std::function<Completions(const TextView&, QTextCursor)>`, which returns
  the items and the range of text they replace.
- **When it opens:** after typing two identifier characters, or one of `"` `<` `@` `:` where
  the provider says it means something; and on Ctrl+Space. It filters as you type (prefix first,
  then contains, case-insensitive), and closes on Esc, on moving away, or when nothing matches.
- **Accepting:** Tab or Enter; Enter with the popup closed is a new line as before.

**The USDA provider** (usdcc_usd, `usda::completions()`), tested apart from the widget:

- **Context** from the cursor's line, tokenized with `usda::tokenize()` from its block state
  (inside a `"""` string: nothing), plus a backward scan over the document for the enclosing
  `def`/`over`/`class` and whether the cursor is in a prim's body, in a metadata `( ... )`, or in a
  property's. Bounded (a few thousand lines), so it stays instant; edits are 32 MB at most anyway.
- **Data** from USD's registries at the time, so plugins and generated schema libraries count:
  `UsdSchemaRegistry`, `UsdPrimDefinition`, `SdfSchema` (metadata fields), `SdfValueTypeNames`,
  `KindRegistry`.

| Where the cursor is | Offered |
|---|---|
| Start of a line in the layer or a prim body | `def`, `over`, `class`, `variantSet`, `uniform`, `custom`, `rel`, value types |
| After `def ` / `class ` | concrete prim types (`Xform`, `Mesh`, …) |
| After a value type in a prim body | the enclosing prim type's and its applied APIs' property names of that type, with their documentation as the detail (`token visibility`, `point3f[] points`) |
| In a metadata `( ... )` | the metadata keys for that spot (layer, prim or property): `kind`, `apiSchemas`, `references`, `instanceable`, `doc`, `customData`, …, and `prepend`/`append`/`delete` before a list op |
| In `apiSchemas = ["…` | API schema names; a multiple-apply one with `:` for its instance name |
| A `token` value with `allowedTokens` | those tokens (`purpose = "…` gives `default`, `render`, `proxy`, `guide`) |
| `kind = "…` | the kinds in `KindRegistry` |
| In `</…>` | prim paths: the panel's stage's, else the ones defined in the text |
| In `@…@` | files and folders next to the layer, as the asset picker lists them |
| A schema library's `schema.usda` | also `customData` keys usdGenSchema reads (`className`, `apiSchemaType`, `apiSchemaCanOnlyApplyTo`, `propertyNamespacePrefix`, …) and the classes defined in the file for `inherits = </…>` |

**Small help while typing** (same phase, each one line of the editor's key handling): a new line
keeps the indentation and indents after `{`, `(` or `[`; typing `}` outdents.

### 11.5 Decisions to make

1. **Where Edit as Text opens?** Recommended: **a USDA panel** (§11.3), the editor the app has
   for USDA, with Find, links and the history. The alternative, a Form / Text switch inside the
   Schema Editor (a `UsdaView` in it, as the Show USDA dialog has), keeps everything in one place
   but makes a second editor host to keep in step with the panel.
2. **What Save writes for a file?** Recommended: **the text as typed**, after the parse check, so
   comments and layout stay. The alternative, `ImportFromString()` then `SdfLayer::Save()`,
   rewrites the file as USD formats it, which the Schema Editor's own Save does anyway.
3. **Which files save directly?** Recommended: **only a File source no stage uses.** A stage's
   layer keeps Apply-to-layer with undo, saved with the stage as now. The alternative, saving
   every File source, would write files a stage has unsaved changes in.
4. **When completion opens?** Recommended: **as you type**, after two characters or a trigger
   character, plus Ctrl+Space. The alternative, Ctrl+Space only, never gets in the way but few
   find it.
5. **Completion in the Script Editor too?** Recommended: **not now**; the widget allows it, but
   Python completion needs Jedi or a language server, which VS Code already brings (EDITORS.md).

### 11.6 Phases

| Phase | Work | Tests |
|---|---|---|
| **1. Editing a file** *(done)* | §11.2: the file's own text, Save as typed with the parse check and `Reload()`, the watcher, asking on close | Save writes the text as typed; a parse error leaves the file as it was; a change on disk refreshes the view, and warns while edited; close with unsaved edits asks; a stage's layer still applies as one undo step |
| **2. Edit as Text** *(done)* | §11.3: `editText` opens or raises a USDA panel on the file, in Edit, at the chosen class | Edit as Text opens the panel editing `schema.usda` at the class; Save there reloads the form; the form's Save while the panel is open shows in the panel |
| **3. Completion** *(done)* | `TextCompleter` in usdcc_ui; `usda::completions()` with the table of §11.4; auto-indent | The provider for each row of the table, on text alone (no widget); the popup's opening, filtering and accepting; a property name from an applied API; a generated schema's types offered |
| **4. Checks while typing** | `Host::checkText`, the Schema Editor's §5.4 checks in the edit bar and gutter | A `schema.usda` error shows at its line before Save |

Phases 1 and 3 are independent; 2 needs 1.

### 11.7 As built

- **Editing a file** (`UsdaView::savesToFile()`): a File source that's a local text file with no
  layer open in USD, or one only the view holds with nothing unsaved. Edit starts from the file as
  it is; the bar's button says **Save** (Ctrl+S in the editor, and Ctrl+Return); Save checks the
  parse, writes through `QSaveFile` and `Reload()`s a layer the view holds. Any other source applies
  to its layer as before.
- **The watcher** (`QFileSystemWatcher`, debounced 100 ms, watched again after a save that replaces
  the file) follows the file whenever a File source is shown. The view's own Save is told apart by
  the file's time and size.
- **The buttons** (since 2026-11-29, replacing the checkable Edit of §9.4): the toolbar has
  **Edit Text** while read-only, and drops it while editing. The bar under the editor then has
  **Save** for a file or **Apply** for a layer, in the accent; it writes and stays in the editor.
  Next to it are **Revert** and **Cancel**, which goes back without the changes and asks first
  (`cancelEditing()`). Cancel reads **Done** when nothing is unsaved, going by the document's
  modified flag. `finishEditing()` writes and goes back in one step.
- **Asking first:** Cancel, and closing the panel (`UsdaViewPanel::canClose()`, with ADS's custom close
  handling, as the viewport has), ask Save (or Apply) / Discard / Cancel. A stage switch while a file
  is being edited keeps the file and the edits: the file isn't the stage's.
- **Deleting a file's folder:** `UsdaView::releaseFiles()` makes every view on a file at or under the
  given paths let go before they're deleted: edits dropped, the stage's root layer shown instead,
  nothing watched or held. Delete Library calls it with what `deletionOf()` removes, since on
  Windows a watched file's folder can't be removed (found by windows-arm64 CI).
- **Edit as Text:** `SchemaEditorHooks::editText` now gets the chosen class too. main.cpp raises a
  USDA panel already on the file, or makes one as a tab of the Schemas panel's area, and calls
  `UsdaView::startEditingAt(/<Class>)`. Without a USDA panel type it falls back to the Script Editor.
- **Completion:** `usdcc::ui::TextCompleter` (usdcc_ui) is the popup: a frameless window that never
  takes the focus, so the editor keeps the keyboard. `usda::completions()` (usdcc_usd_ui) is the
  provider. It scans from the nearest root prim (a `def`/`over`/`class` at column 0, at most 20,000
  lines back) to the cursor, tracking the prim, metadata, dictionary and list it's in and the prim's
  `apiSchemas`. What USD knows is read once (prim types, APIs, value types, metadata keys, kinds), and
  each prim definition's properties once per type and API list. Every row of the §11.4 table is
  covered.
- **Indenting:** `TextView::setAutoIndent()`, on in the USDA editor.
- **Differences from the plan:**
  - The popup stays open while what's typed matches. It closes when the cursor leaves the name, or
    when typing goes under two characters, unless it was opened with Ctrl+Space.
  - Prim paths in a stage's layer come from the stage (the first 20,000). In a file they come from
    the text (`usda::primLines()`), so `inherits = </` in `schema.usda` offers its classes.
  - `MaterialBindingAPI` declares no properties in its schema, so `material:binding` isn't offered;
    what a prim definition lists is.
- **Tests:** `usda_view_edits_files`, `usda_completion` (the provider, on text),
  `usda_completion_in_the_editor` (typing, Tab, Enter, Esc, Ctrl+Space and indenting, then Apply),
  and the round trip in `schema_editor` (Edit as Text, Save in the panel, the form follows, and back).
