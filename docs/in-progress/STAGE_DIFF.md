# Stage Diff (plan)

What is different between two USD stages: prims added and removed, values, time samples,
variant selections, composition. It's shown in a **Stage Diff** view panel inside usdcc, and
printed by **`usdcc_node diff`** for scripts and CI.

**Status:** planned 2026-12-11 ([#275](https://github.com/olihey/usdcc/issues/275)). Phases 1 to 5
are built (§12 to §14) and on `master` since 2026-12-12
([#281](https://github.com/olihey/usdcc/pull/281)), but for the MCP tool, which can be added now that the
server is there ([MCP.md](MCP.md)). §12 to §14 were written the day before, so what they say wasn't compiled or
run is from then; CI builds it and runs its tests. "Checked" means read in this repository or in
OpenUSD's sources at the pinned commit (`deps/usd.json`); everything else is an assumption until
it's tried.

## 1. Decisions

- **The composed stage is compared by default.** That answers *does the scene differ?*,
  including changes that came in through references, payloads, sublayers and variants.
  `--layers` (§7) compares the root layers' authored specs instead, which answers *what did
  someone edit?*.
- **One diff, two outputs.** `StageDiff` (§3) builds a list of changes. The panel shows that
  list and `usdcc_node diff` prints it, so they can't disagree, and tests run on the list itself,
  as `ValidationRun` does for validation ([VALIDATION.md](VALIDATION.md)).
- **The output follows `usdcc_node validate`:** readable lines by default, JSON Lines with
  `--json`, exit code 0 same, 1 different, 2 couldn't run (§5). Those are `diff`'s codes, and
  they happen to match `validate`'s.
- **Values are written as USDA writes them**, with their USD type beside them, not mapped to JSON
  numbers and arrays (§5.3). Large arrays and time samples are summarised.
- **Prims are matched by path.** A rename or a move is one prim removed and one added.
- **No merge, no unified text diff.** The diff is for looking, not for writing a result.
  OpenUSD's `usddiff` already gives a text diff of the USDA, and it ships with usdcc (§2).

## 2. What there is

*Checked:*

- **`usddiff`** (`pxr/usd/bin/usddiff/usddiff.py`): converts both files to USDA with `usdcat` and
  runs a text diff (`$USD_DIFF`, else `$DIFF`, else `diff`, else Python's unified diff). `-f`
  flattens both as stages first, `-q` only says whether they differ, and a `.usdz` is compared
  file by file. It passes the diff program's exit code through. Without `-n` it lets you edit
  the files and writes the edits back. A text diff, nothing more: no summaries, and every
  float format or reordered spec is a difference.
- **`usdcc_node validate`** ([RENDER_NODE.md](RENDER_NODE.md), `src/cpp/node/src/validate_command.cpp`):
  opens the stage with `stageResolverContext()` and `--asset-env`, prints
  `severity: place: message [rule]` lines or `{"event":"finding",…}` JSON Lines, then one summary
  line or `{"event":"done",…}`. `printLine()` writes UTF-8 to stdout. Exit codes 0, 1, 2.
- **View panels** are registered in `registerPanelTypes()` (`src/cpp/app/src/panel_types.cpp`) with a
  stage each. **Busy panels** ([PANEL_BUSY.md](../done/PANEL_BUSY.md)) dim a panel and show progress and
  Cancel while it works off the UI thread.
- **The Stages menu** (`stages_menu.cpp`) has a submenu per open stage (Make Current, Save, Save
  As, Copy Path, Workspace, Views, Close).

## 3. The diff

`usdcc::usd::StageDiff` (`src/cpp/usd/src/stage_diff.cpp`, header in `include/usdcc/usd/`) takes
two `UsdStageRefPtr` and options, and gives a list of `Change`:

```cpp
struct Change {
    enum class Kind { Added, Removed, Changed };
    Kind kind;
    SdfPath path;          // a prim or property path; the absolute root for stage metadata
    std::string field;     // what changed: "default", "timeSamples", "typeName", "variant:lod", ...
    std::string type;      // the value's USD type name, where there is one ("double", "point3f[]")
    std::string oldValue;  // as USDA writes it, empty when added or summarised
    std::string newValue;
    std::optional<ArraySummary> array;      // §4.3
    std::optional<SamplesSummary> samples;  // §4.4
    size_t below = 0;      // an added or removed prim: how many prims below it
};
```

- **Sorted by path** (prims before their properties, fields alphabetically), so the output is the
  same on every run and two outputs can be compared with a text diff.
- **An added or removed prim is one change**, with the number of prims below it. Its children
  and properties aren't listed.
- **It runs off the UI thread** and checks a cancel flag between prims. Reading a stage from a
  worker while the UI thread doesn't edit it is what the USDA panel and validation already do.
- **`Options`:** layers or stage (§7), tolerance (§4.2), whether to look inside instances (§4.5),
  a cap on the number of changes (default none in `usdcc_node`, 10,000 in the panel, with
  "and more" at the end).

## 4. What is compared (stage mode)

### 4.1 Per prim and per stage

| Where | Compared |
|---|---|
| **Stage** | `defaultPrim`, `upAxis`, `metersPerUnit`, `startTimeCode`, `endTimeCode`, `timeCodesPerSecond`, `framesPerSecond` |
| **Prim** | Exists; type name; specifier; `active`; `kind`; applied API schemas; `instanceable`; variant sets and their selections; `hidden`, `documentation`, `customData`, `assetInfo` |
| **Composition** | The prim's references, payloads, inherits and specializes as they compose (`UsdPrimCompositionQuery`), shown as targets added or removed. *Not checked:* whether the query is quick enough for every prim on a big stage; if not, it's an option |
| **Property** | Exists; attribute type and variability; `custom`; default value; time samples; connections; relationship targets; `interpolation` and `elementSize` of primvars; `colorSpace` |

Anything else is metadata a later phase can add when someone misses it.

### 4.2 Values

- **Compared exactly by default.** USDA and USDC both store floats exactly, so the same value
  written both ways is still equal. `--tolerance 1e-6` compares floating-point values (and their
  arrays and vectors) within that tolerance instead.
- **Written as USDA writes them** (`(0, 1, 0)`, `@./tex/wood.png@`, `"text"`). *Not checked* how
  close `TfStringify(VtValue)` gets to the USDA form; Sdf's USDA writer is the fallback.
- **Asset paths** are compared as authored and resolved: if only the resolved path differs, the
  change says so.

### 4.3 Arrays

An array with more than 16 elements is summarised:

- Its length in A and B.
- How many elements differ, for arrays of the same length.
- The largest difference for numbers and vectors (the length of the difference, for vectors).
- The first index that differs.

So `points` on a 50,000-point mesh is one line. Arrays of 16 elements or fewer are written whole.

### 4.4 Time samples

- The sample times of A and B are compared, then the values at the times both have.
- The change gives how many were added, removed and changed, and the frame ranges
  (`frames 10-12, 40`), not the values.
- **Values from value clips** count, because they're the composed values. *Not checked:* how slow
  `GetTimeSamples()` is on clip-heavy stages.
- An attribute with samples in one stage and only a default in the other is a `timeSamples`
  change with the default beside it.

### 4.5 Instances

- **An instance is compared as a prim:** its metadata and what it references. What is inside it
  isn't, because prototype paths (`/__Prototype_1`) differ from one open to the next.
- `--instances` walks into instance proxies (`UsdTraverseInstanceProxies`) and compares what's
  inside each instance. This can be slow on stages with many instances.

### 4.6 Loading

Both stages are opened with every payload loaded (`UsdStage::LoadAll`), as `validate` does.
`--no-payloads` opens them with none loaded, which makes the diff quicker and compares only what
references and payloads point at, not what's inside them. In the app the stages are compared as
they are loaded, and the panel says when the two have different payloads loaded.

## 5. `usdcc_node diff`

```
usdcc_node diff <a> <b> [--json] [--brief] [--layers] [--tolerance <t>] [--instances]
                [--no-payloads] [--asset-env <name>]
```

- `<a>` and `<b>` are anything `UsdStage::Open` takes: a file, a `.usdz`, a URL through usdcc's
  resolvers. Both are opened in the same asset environment.
- It starts without a window, like `validate` (a `QCoreApplication`, plugins and Python loaded,
  so file formats and resolvers from plugins work).
- **Exit codes:** 0 the same, 1 different, 2 couldn't run (a stage that doesn't open, a wrong
  argument). The reason for 2 goes to stderr.
- `--brief` prints nothing except the summary line (or `done`), like `diff -q`.

### 5.1 Text

One change per line: `+` added, `-` removed, `~` changed. Then a summary line:

```
~ /: upAxis: "Y" -> "Z"
+ /World/Sphere (Sphere)
- /World/Props (Xform, and 12 prims below)
~ /World/Cube: variant modelingVariant: "low" -> "high"
~ /World/Cube: references: + @/proj/assets/cube_v2.usda@</Cube>, - @/proj/assets/cube_v1.usda@</Cube>
~ /World/Cube.size (double): 1 -> 2
~ /World/Cube.xformOp:translate (double3): time samples: 3 changed, 1 added (frames 10-12, 40)
~ /World/Mesh.points (point3f[]): 1,204 of 50,000 elements, largest difference 0.03, first at 817
+ /World/Mesh.primvars:st (texCoord2f[])
3 prims added, 1 removed, 6 changed, 9 properties changed (a.usda, b.usdc)
```

- ASCII `->`, not `→`: a Windows console that isn't set to UTF-8 would show garbage.
- The path comes first, so `grep '/World/Mesh'` finds everything about a prim.

### 5.2 JSON Lines

One object per line: `start` first, one `change` per change, `done` last.

```json
{"event":"start","format":1,"mode":"stage","a":"a.usda","b":"b.usdc"}
{"event":"change","change":"changed","path":"/","field":"upAxis","type":"token","old":"\"Y\"","new":"\"Z\""}
{"event":"change","change":"added","path":"/World/Sphere","field":"prim","type":"Sphere"}
{"event":"change","change":"removed","path":"/World/Props","field":"prim","type":"Xform","below":12}
{"event":"change","change":"changed","path":"/World/Cube","field":"variant:modelingVariant","old":"\"low\"","new":"\"high\""}
{"event":"change","change":"changed","path":"/World/Cube.size","field":"default","type":"double","old":"1","new":"2"}
{"event":"change","change":"changed","path":"/World/Cube.xformOp:translate","field":"timeSamples","type":"double3","samples":{"added":[40],"removed":[],"changed":[10,11,12]}}
{"event":"change","change":"changed","path":"/World/Mesh.points","field":"default","type":"point3f[]","array":{"oldLength":50000,"newLength":50000,"changed":1204,"maxDelta":0.03,"firstIndex":817}}
{"event":"done","primsAdded":3,"primsRemoved":1,"primsChanged":6,"propertiesChanged":9,"different":true}
```

- **`format`** in `start` is the version of this schema. Fields may be added without changing it;
  renaming or removing one changes it.
- **`old` and `new` are always strings**, the value as USDA writes it (§4.2), so a `double`, a
  `matrix4d` and an asset path are read the same way. A script that needs numbers parses them, or
  reads the file with USD's Python itself.
- **Time sample lists** are capped at 1,000 times each, with `"more": true` after that.
- It's the same schema the panel's *Save Report* writes (§6.3), and the one Python gets (§8).

## 6. The panel

A **Stage Diff** view panel, registered like the others. It belongs to stage A and has a picker
for B.

### 6.1 Opening it

- **Stages > *stage* > Compare With >** each other open stage, then *File…*, which opens the file
  as a stage just for the diff, not added to the open stages.
- **View Panels > Stage Diff**, which starts with A as the current stage and no B.
- From the Outliner's context menu on a prim: *Compare With > …* compares only that prim and
  what's below it.
- *Compare With Saved* (the stage against its files on disk) is phase 5 (§9.1).

### 6.2 What it shows

```
 A [shot_v3.usda      v]  B [shot_v4.usda      v]  [Swap] [Refresh]   ↻ B changed
 [x] Added  [x] Removed  [x] Changed   Filter: [/World/Mesh__________]
 ┌───────────────────────────────────┬────────────────────────────────────────────┐
 │ ▾ World                         ~ │ /World/Cube                                 │
 │   ▸ Props          (12 below)   - │ Field              A           B             │
 │     Sphere                      + │ variant modelingVariant  low   high          │
 │   ▾ Cube                        ~ │ size               1           2             │
 │       size                      ~ │ xformOp:translate  3 samples changed (10-12) │
 │   ▾ Mesh                        ~ │                                             │
 │       points                    ~ │                                             │
 └───────────────────────────────────┴────────────────────────────────────────────┘
 3 prims added, 1 removed, 6 changed, 9 properties changed
```

- **Left:** a tree with only the prims that changed, or that have a change below them. Rows are
  marked and colored: added, removed, changed. The colors come from the theme
  ([THEMES.md](../done/THEMES.md)) and every row also has a `+`, `-` or `~`, so color isn't the only cue.
- **Right:** the changes for the selected prim, A beside B. A summarised array or sample list
  opens its values on request (a double-click, read then, not stored in the diff).
- **The summary line** at the bottom, the same as the text output's.
- **Selecting a prim** selects it in stage A, or in B when it only exists there, so the viewport
  and the Attributes panel show it. *Show in B* selects it in B.
- **While it works** the panel is busy ([PANEL_BUSY.md](../done/PANEL_BUSY.md)), with Cancel.

### 6.3 Keeping it current

- **No automatic diff after each edit.** When either stage changes (`UsdNotice::ObjectsChanged`),
  the panel shows *B changed* and a Refresh button. Re-diffing a big stage on every edit would be
  too slow.
- **Copy** copies the selected changes as text lines (§5.1). **Save Report…** writes the whole diff
  as text or JSON Lines (§5.2).
- **Closing B** empties the panel and says why.

## 7. `--layers`: comparing layers

The root layers' specs compared, nothing composed. In the app it's a checkbox on the panel, and
*Compare With File…* in the Layers panel's context menu.

- **Specs:** added, removed, and each field that changed (`SdfLayer::Traverse` on both, matched by
  path).
- **List ops** (references, payloads, `apiSchemas`, sublayers, relationship targets) compared as
  list ops: items added or removed in each of prepend, append, delete and explicit.
- **Child order** (`primChildren`, `propertyChildren`) compared only when the same children are
  in a different order, which is reported as *reordered*.
- **Variant specs** are under their prims, by their full path
  (`/World/Cube{modelingVariant=high}`).
- Values, arrays and time samples as in stage mode (§4.2 to §4.4).
- **Only the root layers.** Their sublayers aren't compared. *Open question:* also compare
  sublayers matched by their identifier (§10).

## 8. Python

`usdcc.usd.diff_stages(a, b, layers=False, tolerance=0.0, instances=False)` returns a list of
dicts in the JSON form (§5.2, without `event`). It runs on the calling thread. MCP gets a tool with
the same arguments.

## 9. Problems

### 9.1 Compare With Saved

The obvious use, *what did I change since saving?*, is the hardest: opening the same file again
gives back the layers already open, with their unsaved edits (Sdf's layer registry). The saved
version has to be read into anonymous layers (`SdfLayer::OpenAsAnonymous`), and a stage built
from them whose sublayers and references also point at the saved copies. For the root layer only,
`--layers` mode is simple: the open root layer against an anonymous copy of its file. Phase 5
starts with that, and the full stage comes after it, if it's needed.

### 9.2 Others

- **Size:** two big stages open in one process is twice the memory. In the app, B opened from a
  file for a diff is closed with the panel.
- **Different asset environments** for A and B (a shot against its published version on another
  server): both use the same one for now. *Open question* (§10).
- **Unsaved edits** are compared as they are in memory, both in the app and in Python.
- **Session layers** are part of the composed stage, so a stage with session edits differs. The
  panel says when either stage's session layer isn't empty.
- **Unresolved references** are compared as authored. Each stage's composition errors are listed
  at the top of the diff (text: lines starting with `!`; JSON: `{"event":"warning",…}`), not as
  changes.

## 10. Open questions

1. **`--instances` on or off by default?** Recommended: **off**. It's slow, and most diffs are
   about what the instances reference.
2. **Separate asset environments** (`--asset-env-a`, `--asset-env-b`)? Recommended: **when asked
   for**.
3. **Sublayers in `--layers` mode**, matched by identifier? Recommended: **later**, after the
   root layer works.
4. **Rename detection** (a prim removed and one added with the same type and children)?
   Recommended: **not planned**. It guesses, and a guess in a diff is worse than two lines.
5. **Highlighting changed prims in the viewport** (added in green, changed in amber)? Recommended:
   **after phase 3**, through the selection overlay ([VIEWPORT_SELECTION.md](../done/VIEWPORT_SELECTION.md)).

## 11. Phases

| Phase | Work | Tests |
|---|---|---|
| **1. The diff** | `StageDiff` in stage mode (§3, §4), sorted, cancellable | Two small stages per row of §4.1; arrays and samples summarised; a float written in USDA and USDC is equal; a reference changed only in the referenced file shows; an instance with different contents is equal without `--instances` and different with it |
| **2. `usdcc_node diff`** | §5: text, JSON, `--brief`, exit codes | Exit codes 0, 1, 2; the text and JSON of a fixed pair of stages compared with expected files; output the same on two runs |
| **3. The panel** | §6: opening it, tree and table, busy, Refresh, Copy, Save Report | Opened from the Stages menu; selecting a removed prim selects it in A; an edit shows *changed* |
| **4. `--layers`** | §7 | List ops, reordered children, variant specs |
| **5. Compare With Saved, Python, MCP** | §8, §9.1 (root layer first) | An unsaved edit is the only change; Python gives the JSON's dicts |

## 12. As built: phases 1 and 2

Written 2026-12-11. `StageDiff` and its tests were compiled and run on Linux against a minimal
OpenUSD built from the pinned commit (no imaging, no Python). usdcc itself wasn't built there:
`usdcc_node diff` and the CMake changes are not compiled yet.

- **Code:** `include/usdcc/usd/stage_diff.h`, `src/stage_diff.cpp` (the diff, `usdaText()`, the
  text and JSON lines); `src/cpp/node/src/diff_command.cpp`; tests in `tests/stage_diff_test.cpp` and
  a line in `node_test.cpp`.
- **Where it differs from the plan above:**
  - **Composition arcs** are written by what they target, not as authored: `</Models/Small>` for
    one into the stage's own layers, `@<layer identifier>@</path>` for one into another file
    (`UsdPrimCompositionQuery`'s target node). The authored asset path isn't on the arc. Implicit
    and ancestral arcs are left out.
  - **Lists** (applied schemas, arcs, connections, relationship targets) are one change with the
    items added and removed: `"items":{"added":[...],"removed":[...]}` in JSON, `+ a, - b` in text.
  - **Stage metadata** changes are counted on their own: `stageChanged` in `done`, "1 stage
    setting changed" in the summary line.
  - **Properties** are those authored on either side; a schema's property with only its fallback
    on both isn't compared.
  - **Order:** the walk's order (stage, then each prim: its fields alphabetically, its properties
    by name, its children by name), not a sort of all paths. The same on every run.
  - `--brief` stops at the first change. `--layers` answers that it isn't built yet.
  - Instance proxies' composition arcs aren't compared (`UsdPrimCompositionQuery` on a proxy).
- `fieldText()` and `valuesText()` give a change's two halves, which the panel's table shows.

## 13. As built: phase 3

Written 2026-12-11, not built: Qt 6 and a minimal OpenUSD were enough to check that
`stage_diff_view_panel.cpp`, `stages_menu.cpp` and `stage_diff_panel_test.cpp` compile
(`-fsyntax-only`), not to link or run them. `panel_types.cpp` needs OpenUSD's imaging and
wasn't checked.

- **Code:** `include/usdcc/usd/stage_diff_view_panel.h`, `src/stage_diff_view_panel.cpp`;
  registered as `stageDiff` in `panel_types.cpp`, with its show hook and the prim menu entry;
  *Compare With* in `stages_menu.cpp`; `tests/stage_diff_panel_test.cpp` in `usdcc_ui_tests`.
- **The panel:** A is the panel's stage (its Stage dropdown), B a dropdown beside it: the other
  open stages, a file chosen for it, and *File...*. Picking B compares. Compare in the toolbar
  and the options menu; the options menu also has *Compare Inside Instances*, *Compare Whole
  Stage*, *Copy All Changes* and *Save Report...* (text, or JSON Lines for `.jsonl`).
- **Where it differs from §6:**
  - **No Swap:** A is the panel's stage, so swapping would move the panel to B. Open the panel
    on B instead.
  - **The Outliner** has *Compare in Stage Diff* (a prim menu entry, so every prim context menu
    has it): the clicked prim and what's below it, with the panel's B, or asking for one.
  - **Out of date** is said in the status line ("a.usda changed since. Compare again to
    update."), with the rows dimmed; Compare is the refresh.
  - **Select in B** is in the tree's context menu, as *Select in b.usda*, only when B is an open
    stage. Selecting a prim only in B selects it there.
  - **Colours** are fixed, as the Validation panel's severities, not from the theme.
  - **A file as B** opens with the asset environment remembered for its folder.
  - **The stage's own file as B** compares A with itself: the layers are the same, unsaved
    edits included (§9.1), so nothing differs. The test compares with a copy.

## 14. As built: phases 4 and 5

Written 2026-12-11. Layer mode and its tests were compiled and run as in §12; the panel's changes
and its test compile (`-fsyntax-only`, as in §13). `usdcc_node diff` now compiles too (`-fsyntax-only`), which
found the diff's `Options` hidden by `usdcc_node`'s own. The Python binding and the Python test
are not compiled: there was no OpenUSD with Python to build against.

- **Layer mode** (`--layers`, *Compare Layers* in the panel's options menu, `layers=True` in
  Python): `StageDiff` built from two `SdfLayerHandle`s, or from two stages, when it takes their
  root layers. It walks the specs of both from the root (or `--root`), matched by path:
  - a spec only on one side is one `+`/`-` line, "and N prims below" as in stage mode;
  - fields alphabetically, values as in stage mode; time samples summarised (§4.4);
  - list ops (references, payloads, inherits, specializes, `apiSchemas`, connections, targets)
    as items with their list: `+ prepend @./b.usda@ (offset = 10)`, `- delete </A>`; sublayers
    as items too, with their offsets; identity sublayer offsets aren't a change;
  - variant selections one change per set, `variant look: "red" -> "blue"`, as in stage mode;
  - **child order** only when the same names are in a different order, as `order of children`
    and `order of properties` with both lists (not "reordered");
  - **variant specs** by their full path (`/Cube{look=red}.size`), counted on their prim in the
    panel's tree and in the summary.
  - Stage metadata is the pseudo-root's fields, so it's at `/` (`~ /: upAxis: "Y" -> "Z"`).
- **`usdcc_node diff --layers`** opens both stages without payloads (only the root layers are
  read anyway) and writes `"mode":"layers"` in the JSON start line.
- **Compare With Saved** (*Saved File* in the panel's B dropdown, and Stages > *Compare With* >
  *Saved File*): the root layer's file read again into an anonymous layer
  (`SdfLayer::OpenAsAnonymous`, which doesn't go through the layer registry) and compared in
  layer mode with the open root layer, saved as A and the open layer as B, so `+` is what was
  added since saving. Headers say `a.usda (saved)` and `a.usda`. Root layer only, as §9.1 planned;
  edits in sublayers or referenced files aren't shown. Not offered for a stage with no file.
- **Not done:** *Compare With File...* in the Layers panel's context menu (§7); the panel's B
  dropdown with *Compare Layers* on does the same.
- **Python:** `usdcc.usd.diff_stages(a, b, layers=False, tolerance=0.0, instances=False,
  root=None)`, any two `Usd.Stage`s. The native `stage_diff` (in `bind_usd.cpp`) runs with the
  GIL released and returns the JSON lines; the wrapper parses them and drops `event`. The
  summary isn't returned: count the dicts' `change`. Test: `tests/stage_diff_python_test.cpp`.
- **MCP:** no tool yet. The server only reads so far (docs/in-progress/MCP.md §12). Its `run_python` tool
  will reach `diff_stages`; a dedicated tool is only worth it if that proves awkward.
