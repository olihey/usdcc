# Performance baseline

Where usdcc spends time on large stages, measured in the running app: the numbers that
pick the next performance work. [CODE_ASSESSMENT.md](CODE_ASSESSMENT.md) §4 found its
performance problems by reading the code. Five of them were fixed and measured one piece
at a time (#184 Outliner, #186 viewport frames, #188 batch edits, #189 Dope Sheet and
Curve Editor, #193 Property Sheet). This is the first measurement of the whole app, after
all five. The scripts are in [tools/perf](../tools/perf/README.md), so the run can be
repeated after each change.

## 1. Summary

Most everyday actions are fast now, even on 100k prims: a drag or a scrub step costs the
UI thread 1–3 ms without the viewport and 4–8 ms of CPU with it. The panels open in
under 0.2 s, apart from the USDA view, and the Dope Sheet, Curve Editor and Property
Sheet stay quiet while dragging. Five things are not fast. Two of them aren't in §4 at
all, and one is far worse than §4 says:

1. **Deleting many children of one prim is quadratic, in the undo recorder.** Deleting
   5,000 of 10,000 siblings takes 34 s, and its undo and redo take about 135 s each. The
   cost is usdcc's own: the recorder diffs the parent's child list with linear searches,
   once per removed prim, and replays it the same way.
2. **The Outliner removes rows one parent at a time through its filter proxy.** Deleting
   8,192 prims under 2,048 parents, with the tree expanded, returns in 0.4 s and then
   keeps the UI thread busy for 85 s; redo takes 54 s.
3. **The selection outline doesn't scale to instances.** With the viewport on screen,
   Select All on the instancing stage (110k prims, mostly instance proxies) hung for
   970 s, and a second try was stopped after 13 minutes. An undo that brings back 5,000
   selected instances adds 112 s. On the 100k plain stage, Select All takes 4.7 s on
   screen against 1.3 s without the viewport.
4. **Select All reads every attribute of every selected prim for the timeline's keys,**
   about 1 s of the 1.3 s on 100k prims.
5. **Changing a large selection costs O(changed rows × shown rows) in the Outliner,**
   0.36–0.4 s to clear 100k selected prims.

§5 ranks what to fix, with the file and line each profile points at. Each has an issue:
#210 to #214 in the order above, and #215 for the smaller ones.

All five are fixed since (#218, #219, #222); §5 says under each what the fix measured. Open
are #215's smaller ones and #221, a selection of many instances that aren't all of their
siblings. The numbers above and in §4 are the run before the fixes: it hasn't been repeated.

## 2. Machine, build and method

| | |
|---|---|
| Machine | MacBook Pro (Mac17,9), Apple M5 Pro, 18 cores (6 Super, 12 Performance), 64 GB, macOS 27.2.1, built-in 3024×1964 Retina display |
| Commit | `a6c768b` (master, 3 December 2026), with #184, #186, #188, #189 and #193 in |
| Build | RelWithDebInfo (`-O2 -g -DNDEBUG`), Ninja, arm64; OpenUSD 0.26.8 with oneTBB; Qt 6.11.1; PySide 6.11.1; Python 3.13 |
| Launch | `USDCC_TEST_PROFILE=perf-baseline` (its data wiped before each run), `--no-startup-scripts --no-plugins --no-editor-link --script tools/perf/drive_app.py`, the stage opened by the script into the default layout (Outliner, Viewport, Attributes side by side, 1280×800 window) |
| Runs | Each stage 3 times, a fresh app and a fresh copy of the stage each time; the tables give the median |
| Date | 3 December 2026 |

Two platforms, because Hydra needs a real window:

- **Offscreen** (`QT_QPA_PLATFORM=offscreen`): no viewport frames. The UI thread's own
  work in panels, models and USD.
- **On screen** (`cocoa`): the window on the display, with the viewport rendering
  (Storm, Metal) and the selection outline.

**How an action is timed** (`tools/perf/drive_app.py`). The action runs from the event
loop, outside the script's own undo step, the way a menu click or key press would. Then
the loop is pumped until it has been quiet for 0.7 s, longer than the longest debounce in
the app (the USDA view's 500 ms). That way deferred panel refreshes, model updates and
viewport frames count too.

- **busy** sums the call plus the time spent inside each event-loop pump afterwards: the
  UI thread's time for the action, without the idle waits. The tables give this number.
- **CPU** is the UI thread's CPU time over the same span (`time.thread_time`).
- Paced actions (drags, scrubs) take one step per 1/60 s, as mouse moves and playback
  would, and give the time **per step**.

**On screen, use the CPU column for the paced actions.** There, `busy` includes time that
Qt's Cocoa dispatcher spends inside AppKit's event fetch during `processEvents()`. In the
scrub profile, 533 of the 763 samples under `processEvents` were in
`-[NSApplication nextEventMatchingMask:…]`, mostly waiting. A 4–8 ms CPU step shows up as
an 11–12 ms busy step. For the one-off actions, busy and CPU differ by a third at most,
so the tables give busy.

What drives each action, through the app's own code paths:

| Action | How |
|---|---|
| open stage | `usdcc.usd.open_stage()`, as File > Open Stage |
| select one prim / none | `usdcc.usd.select()`, as a click in the Outliner |
| select all | Edit's Selection > All (`SelectionMenu`, `prim_selection::allPrims`), instance proxies included |
| expand whole Outliner | Shift+click on the root's arrow (`OutlinerViewPanel::setSubtreeExpanded`) |
| transform drag | One undo edit; 100 writes of `xformOp:translate` (a key at the current frame if it is animated), one per 1/60 s |
| gizmo drag | The Move tool's centre handle, dragged with mouse events sent to the viewport window: press on the prim's origin as the camera projects it, 100 moves 2 px apart, release. Checked: the prim moved and a "Move" undo step was left, in every run used |
| set transform 100× | 100 separate undo steps, back to back, no pacing |
| scrub 100 frames | `usdcc.usd.set_current_time()` for 100 frames, one per 1/60 s |
| open *panel* | `usdcc.app.open_view_panel(id)`. The panels stay open, stacked so that all show, for the two "panels open" rows, then are closed |
| delete | The selected prims, by the Outliner's Delete shortcut (`OutlinerViewPanel::deleteSelected`) |
| undo / redo delete | `usdcc.usd.undo()` / `redo()`. Checked: all deleted prims gone, back, gone |
| save | File > Save Stage (queued by the action, so timed in the event loop). Checked: the file was written |

The large delete removes 8,192 leaf Xforms (49k prims under 2,048 parents) on
`deep_100k`, the four grids on `heavy_mesh`, 125 of the 250 animated Xforms on
`anim_1000`, and 5,000 of the 10,000 instanceable props on `instancing`.

**Noise.** The machine was otherwise idle, but other sessions on it started their own
usdcc tests at times; one was seen during a profiling run. The large costs (over 0.5 s)
agree from run to run to within about ±20%. The smaller actions and the paced steps
sometimes differ by up to 2× in one run of three: the per-run files have all three
values. On `instancing` on screen, one run of three was 2–3× faster across the board
(its camera was framed differently, judging by where the gizmo press landed). So in the smaller rows, read a difference under
2× as noise, and anything below 20 ms as "small".

## 3. The test stages

Made by `tools/perf/make_stages.py` (OpenUSD's Python, no numpy; deterministic), binary
`.usdc`:

| Stage | What | Prims (with instance proxies) | File |
|---|---|---:|---:|
| `deep_100k` | `/World` and 7 levels of 4-way Xforms (21,844 Xforms), each of the 16,384 leaves with 5 cube Meshes (81,920 Meshes); a translate op on each Xform, `displayColor` on each Mesh | 103,765 | 3 MB |
| `heavy_mesh` | 4 grid Meshes of 1,500 × 1,500 points (2.25 M points and quads each); normals, `st`, `displayColor` and a float `weight`, all per vertex | 5 | 189 MB |
| `anim_1000` | 250 Xforms with a Cube each; on each Xform, translate, rotateXYZ, scale and a custom double animated with a sample on every frame 1–500 (1,000 attributes, 500,000 samples) | 501 | 7 MB |
| `instancing` | 10,000 instanceable Xforms referencing a 10-Mesh class prim (100,000 instance-proxy Meshes), and a PointInstancer with 3 prototypes and 500,000 instances | 110,019 | 17 MB |

```bash
PYTHONPATH=<OpenUSD>/lib/python3.13/site-packages python3 tools/perf/make_stages.py <folder>
```

## 4. Results

The median of 3 runs, in ms unless marked s. **off**: offscreen, the UI thread's busy
time. **on**: on screen, the same. For the paced rows: ms per step, with the UI thread's
CPU per step in brackets. n/m: not measured (§6). The per-run files keep every column
(sync, CPU, done-after, worst step, steps over 16.7 ms).

| Action | deep_100k off | deep_100k on | heavy_mesh off | heavy_mesh on | anim_1000 off | anim_1000 on | instancing off | instancing on |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| open stage | 197 | 1.3 s | 45 | 235 | 34 | 45 | 75 | 359 |
| select one prim | 34 | 1.4 s | 71 | 154 | 37 | 43 | 57 | 262 |
| select none | 15 | 22 | 25 | 44 | 11 | 18 | 17 | 53 |
| select all (Selection > All) | 1.3 s | 4.7 s | 32 | 70 | 137 | 160 | 1.1 s | **970 s** (1 run) |
| select none after all | 362 | 462 | 16 | 37 | 10 | 20 | 160 | 46 |
| expand whole Outliner | 118 | 111 | 8.4 | 12 | 7.2 | 10 | 79 | 20 |
| select one prim, Outliner expanded | 17 | 152 | 59 | 79 | 21 | 34 | 32 | 89 |
| select all, Outliner expanded | 1.3 s | 4.5 s | 46 | 73 | 127 | 167 | 881 | n/m (hangs) |
| select one prim again | 393 | 580 | 62 | 82 | 25 | 49 | 175 | 70 |
| transform drag, 100 moves | 0.8 (0.7) | 12 (5.3) | 2.9 (2.9) | 13 (5.1) | 1.3 (1.2) | 11 (4.3) | 2.6 (2.6) | 34 (7.5) |
| gizmo drag (Move tool), 100 mouse moves | n/m | 12 (6.1) | n/m | 12 (5.8) | n/m | 11 (5.9) | n/m | 34 (8.3) |
| set transform 100× (100 undo steps) | 7.2 | 35 | 13 | 40 | 12 | 42 | 12 | 54 |
| scrub 100 frames | 1.1 (1.0) | 11 (5.6) | 1.8 (1.8) | 11 (5.1) | 1.2 (1.1) | 11 (7.8) | 1.9 (1.8) | 31 (3.4) |
| open Property Sheet | 41 | 56 | 106 | 108 | 43 | 67 | 60 | 64 |
| open Dope Sheet | 79 | 120 | 60 | 114 | 37 | 126 | 108 | 142 |
| open Curve Editor | 15 | 71 | 19 | 76 | 17 | 78 | 22 | 102 |
| open Material Editor | 96 | 167 | 114 | 161 | 102 | 153 | 113 | 202 |
| open Layer Editor | 22 | 78 | 29 | 84 | 21 | 71 | 27 | 118 |
| open USDA view | 839 | 807 | 31 | 79 | 223 | 245 | 398 | 469 |
| open Dependencies | 103 | 155 | 24 | 70 | 14 | 58 | 49 | 133 |
| open Schemas | 52 | 108 | 67 | 110 | 53 | 92 | 76 | 160 |
| open Validation | 16 | 64 | 33 | 61 | 16 | 53 | 26 | 58 |
| scrub 100 frames, panels open | 0.9 (0.8) | 6.4 (4.2) | 2.3 (2.3) | 6.4 (4.2) | 1.6 (1.5) | 8.9 (6.4) | 2.6 (2.5) | 24 (2.1) |
| transform drag, panels open | 1.3 (1.2) | 6.9 (5.0) | 2.0 (2.0) | 6.9 (4.9) | 1.7 (1.6) | 7.6 (5.4) | 3.2 (3.2) | 24 (8.0) |
| gizmo drag, panels open | n/m | 7.1 (5.1) | n/m | 7.1 (4.9) | n/m | 7.6 (5.4) | n/m | 24 (8.0) |
| close the panels | 29 | 83 | 63 | 109 | 31 | 85 | 46 | 137 |
| delete (Outliner Delete key) | **85 s** | **71 s** | 56 | 83 | 34 | 59 | **34 s** | **35 s** |
| undo delete | 651 | 2.3 s | 76 | 212 | 116 | 138 | **139 s** | **251 s** |
| redo delete | **54 s** | **47 s** | 35 | 54 | 40 | 70 | **138 s** | **132 s** |
| save (File > Save Stage) | 662 | 657 | 20 | 44 | 11 | 42 | 45 | 66 |

Peak memory (`ru_maxrss`, median):

| | deep_100k | heavy_mesh | anim_1000 | instancing |
|---|---:|---:|---:|---:|
| offscreen | 1.6 GB | 0.8 GB | 0.5 GB | 1.9 GB |
| on screen | 6.2 GB | 2.4 GB | 0.9 GB | 2.4 GB |

Reading the table:

- **Interactive steps are fine except with heavy instancing on screen.** Every drag and
  scrub step stays well under a 16.7 ms frame on the UI thread offscreen, and at 4–8 ms
  of CPU on screen. On `instancing` (500k point instances), each on-screen step takes
  24–34 ms of UI-thread time but only 2–8 ms of CPU: the UI thread waits rather than
  works, and all 100 steps miss 60 Hz. With the panels stacked, the viewport is 28 px
  tall, which is why the "panels open" rows are cheaper on screen.
- **The fixed panels hold.** With all nine panels open, a drag step costs about the same
  as without them, so the Dope Sheet (#189), Property Sheet (#193) and deferred refresh
  (#191) work as intended.
- **The viewport's first frame and first outline cost seconds on 100k prims.** Opening
  takes 1.3 s on screen against 0.2 s offscreen; the first selection takes 1.4 s
  against 34 ms, when the selection overlay builds its second Storm scene (§4 #3).
  Memory on screen is 4× offscreen on `deep_100k`.
- **The delete rows are the outliers:** five numbers between 34 s and 251 s, two causes,
  covered next.

## 5. Hotspots and what to fix next

Profiled with macOS `sample` at 1 ms on the actions above, one extra run per stage and
platform (`run_baseline.py --profile`; the hang with a 3 s sample taken while it ran).
`tools/perf/sample_report.py` charges each UI-thread sample to the library its leaf frame
is in, and to the deepest usdcc frame on its stack. Lines are at commit `a6c768b`.

Ranked by what a user waits for, times how likely they are to meet it.

### 1. Undo recording of child lists is O(k·n²): new, not in §4 (#210)

`delete`, `undo` and `redo` on `instancing`: 34 s, 139 s and 138 s, nearly all of it inside
the call. Profile: 98% of the delete is in usdcc's own code at `undo_manager.cpp:116`
(`EditRecorder::_OnSetField` → `childListInverse`). Undo is 74% in the inverse lambda
`childListInverse` returns and 25% in recording the redo.

- Each removed prim sets its parent's `primChildren` once (`SdfChangeBlock` batches the
  notices, not the spec edits). For each set, `childListInverse` (`undo_manager.cpp:246`)
  copies the whole old and new lists and finds the added names with `std::find` over the
  old list: O(n²) per removed prim, with n the parent's child count.
- The inverse it returns does the same again at undo time, with three linear `has()`
  calls per child: O(n²) per prim per undo or redo.
- 5,000 removals under one 10,000-child parent: about 5,000 × 10⁸ comparisons. Nothing
  here is about instancing: any prim with thousands of children has the cost, such as a
  flat scene of props, a scattered layout, or an import.
- **Fix:** coalesce a run of sets of the same child-list field into one inverse, keeping
  the first `before`. The generic path just below already does this for other fields
  ("within a run of sets of one field only the first old value matters"). Then use hash
  sets in `childListInverse` and its lambda. Expected: from O(k·n²) to O(n), from minutes
  to milliseconds.

- **Since #210's fix (#219):** a run of sets of one child list is one inverse, worked out
  with hash sets. Its test deletes every other one of 10,000 siblings, undoes and redoes
  it: 0.3 s, 0.03 s and 0.04 s where the old recorder took 36 s, 138 s and 135 s. The
  table in §4 is still the run before it.

### 2. Outliner: one removal per parent through `QSortFilterProxyModel`: §4 #1, a part #184 left (#211)

`delete` and `redo` on `deep_100k`: 85 s and 54 s, after a call that returns in 0.4 s.
Profile: 89% under `UsdPrimTreeModel::syncChildren` at `usd_prim_tree_model.cpp:244`
(`beginRemoveRows`). The leaves are all Qt: `QSortFilterProxyModelPrivate::
create_mapping_recursive` 19%, `rowsAboutToBeRemoved` 14%, `source_to_proxy` 13%,
`create_mapping` 12%, plus `UsdPrimTreeModel::parent` 10%
(`usd_prim_tree_model.cpp:399–407`).

- #184 made a resync incremental: each parent whose children changed gets its own
  `beginRemoveRows` run. With 8,192 deletions under 2,048 parents, that is 2,048 removal
  signals.
- The Outliner's `PrimTreeFilterProxy` (`outliner_view_panel.cpp:75`) answers each of
  them by remapping, and with persistent indexes for 100k expanded rows that is O(rows)
  every time.
- The tree was fully expanded here; with it collapsed, the cost is probably much
  smaller (not measured).
- **Fix:** above a threshold of parents in one resync (some hundreds), emit one
  `layoutAboutToBeChanged`/`layoutChanged`, or reset with the view state saved, instead
  of per-parent removals. Or let the proxy pass through unchanged while no filter is
  set, so it keeps no mapping of its own.

- **Since #211's fix (#218):** past 16 row signals, the rest of a resync goes inside one
  layout change. `deep_100k`, offscreen, median of 3: delete 79 s → 1.6 s, redo 46 s →
  1.1 s.

### 3. The selection outline with instances, and its first build: §4 #3 (#212)

- **Select All on `instancing`, on screen: 970 s** (one run; the second was stopped after
  more than 13 minutes). Profile: 100% under `SelectionOverlay::renderMask`
  (`selection_overlay.cpp:336`, `RenderBatch`) → `HdxSelectionTask::Prepare` →
  `HdxSelectionSceneIndexObserver::_ComputeSelection`, in parallel over the selected
  paths. Each path asks for visibility through `HdFlatteningSceneIndex` and
  `UsdImaging_NiInstanceAggregationSceneIndex`, with heavy mutex contention (the
  `pthread_mutex` leaves are 30%).
- **Undo of the delete on `instancing`, on screen: 251 s against 139 s offscreen.** The
  extra 112 s is the same path: undo brings back a selection of 5,000 instances.
  Profile: 46% `renderMask:336`, the rest the undo itself (item 1).
- **`deep_100k` on screen:** undo of the delete takes 2.3 s against 0.65 s offscreen,
  35% of it in `renderMask` (lines 329 and 336) and 24% in
  `HydraViewportWindow::renderNow` (`hydra_viewport_window.cpp:2062`). Select All takes 4.7 s against 1.3 s offscreen
  (`HydraViewportWindow::setSelectedPaths`, `hydra_viewport_window.cpp:1304`, is 11% of
  it). The first selection takes 1.4 s, the overlay populating its second Storm scene.
  Peak memory is 6.2 GB on screen against 1.6 GB.
- **Fix:**
  - Hand the overlay's engine the fewest paths that cover the selection: an ancestor
    instead of all its selected descendants, and the instance rather than its proxies.
    `renderRoots()` already collapses instancing for the render roots, but `SetSelected`
    still gets every path (`selection_overlay.cpp:334`).
  - Above some thousands of selected prims, draw a cheaper outline (bounds) or none.
  - Longer term, as §4 #3 says: take the outline from the main render's id buffer, so
    there is no second scene or second copy of the stage in memory.

- **Since #212's fix:** the viewport and the overlay give Hydra
  `prim_selection::highlightCover()` of the selection, the fewest paths it highlights the
  same. Select All on `instancing` is one path: 0.6–1.0 s on screen (3 runs), against the
  970 s hang; Hydra's part of it, measured headless, is 59 ms. On `deep_100k`, Hydra's part
  of Select All went from 1,233 ms to 226 ms (headless). Left over, as #221: a selection
  of many instances that aren't all of their siblings still costs Hydra about 23 ms per
  instance, so the undo that restores 5,000 selected instances still took 253 s on screen.

### 4. Select All reads every attribute for the timeline's keys: new, not in §4 (#213)

Select All on `deep_100k`: 1.3 s offscreen. Profile: 76% under
`anim::animatedAttributes` (`anim_edit.cpp:171–172`), called from
`TimelineBar::refreshKeys` (`timeline_bar.cpp:292`, through `selectionKeyTimes` and
`selectionAnimatedAttributes`, `:249–257`), 100 ms after any selection change. That is
`GetAttributes()` and a time-samples query for each attribute of all 103,765 selected
prims. On `instancing` it is 55% of the 1.1 s.

- **Fix:** past a selection size (a few hundred prims), don't show key ticks (or compute
  them on a worker with `core::Latest`); and test `ValueMightBeTimeVarying()` or the
  authored-sample count before listing times.

- **Since #213's fix:** `anim::primsKeyTimes()` asks an instance proxy's prototype prim
  once for all its proxies, and only attributes with opinions (all of them where value
  clips may reach the prim). Every prim's key times, headless: `deep_100k` 702 → 280 ms,
  `instancing` 744 → 114 ms. Select All offscreen (busy, median of 3): `deep_100k`
  1,878 → 848 ms, `instancing` 1,767 → 553 ms.

### 5. Outliner selection highlight: one `dataChanged` per ancestor: §4 #1, a remainder (#214)

On `deep_100k`: "select none after all" 362 ms and "select one prim again" 393 ms,
offscreen. Profile: 66–77% under `UsdPrimTreeModel::setSelectedPaths`
(`usd_prim_tree_model.cpp:125–137`), whose loop emits one `dataChanged` per ancestor
whose highlight changed (21k ancestors here). Each one goes through the proxy to
`QTreeViewPrivate::viewIndex`, a linear search of the shown rows (65–75% of leaf time).
On screen, `OutlinerViewPanel::expandAncestors` (`outliner_view_panel.cpp:633`, a
`QTreeView::expand` per ancestor) is another 22% of Select All.

- **Fix:** past a threshold, one `dataChanged` over each changed parent's full child
  range, or one for the whole column. Skip `expandAncestors` for very large selections,
  or expand with a single `expandRecursively` on the common ancestors.

- **Since #214's fix (#218):** a selection change is one `dataChanged` per parent over its
  changed rows, and the Outliner opens a selection's ancestors with one layout. Clearing a
  100k selection on `deep_100k`, offscreen: 351 → 104 ms.

### Smaller, already known, measured here (#215)

| What | Measured | Profile | §4 |
|---|---|---|---|
| USDA view opens by exporting the layer on the UI thread | 839 ms (`deep_100k`), 398 ms (`instancing`) | 57% `UsdaView::refresh` → `SdfLayer::ExportToString` (`usda_view.cpp:1087`); 7% `usda::lineStates` (`usda_syntax.cpp:218`) | #13 |
| Click-select in the viewport renders a full-scene pick | about 1.2 s on `deep_100k` (seen when the profiling run's press missed the gizmo) | `HydraViewportWindow::pickPrim` → `UsdImagingGLEngine::TestIntersection` (`hydra_viewport_window.cpp:1506`) | not listed |
| Save on the UI thread | 662 ms on `deep_100k` (3 MB `.usdc`) | 98% `layer_actions::saveLayer` → `SdfLayer::Save` (`layer_actions.cpp:544`), all OpenUSD's crate writer | not listed |
| Dependencies walks the stage when it opens | 103 ms on `deep_100k` | `compositionArcs` (`composition_arcs.cpp:87–131`) | #8 |
| Opening `deep_100k` on screen | 1.3 s against 0.2 s offscreen | 62% `StageManager::loadUsdStage` (`stage_manager.cpp:32`); the rest Hydra populating | not listed |

### What isn't worth doing now

- **Viewport per-frame work (§4 #2, #4, #15).** On screen, a drag or scrub step costs 4–8
  ms of UI-thread CPU on 100k prims and on 9 M points. The scrub profile on
  `deep_100k` has no usdcc frame among its samples. #186 has done its job here.
- **Dope Sheet, Curve Editor and Property Sheet (§4 #5, #7).** They open in 15–126 ms and
  add nothing visible to a drag with them shown.
- **Batch edits (§4 #6).** Delete itself (`deletePrims`, with `dropPointers`) is about 1%
  of either delete profile; what's left is the undo recorder (item 1) and the Outliner
  (item 2).

## 6. What wasn't measured

- **The gizmo drag offscreen.** The offscreen matrix ran before the driver had the gizmo
  step; it works offscreen too (a one-run check on `anim_1000`: 3.1 ms a step, the prim
  moved), but offscreen there are no frames, so the emulated drag (the same writes in
  one undo edit) tells the same story.
- **Select All on `instancing` on screen.** It hung (above): one run reached 970 s, a
  second was stopped. The three on-screen runs of that stage skip both Select All rows
  (`--skip`), so the rows after them run with no 110k selection behind them.
- **Real drags at the display's rate.** The paced steps are 1/60 s apart; real mouse
  moves come as fast as the OS sends them.
- **GPU time.** It isn't measured; the on-screen numbers are the UI thread's.
- **Windows and Linux.** Only macOS; on the other platforms the scripts run, but
  `--profile` needs a different sampler.

## 7. Repeating it

See [tools/perf/README.md](../tools/perf/README.md). In short, with a RelWithDebInfo build
in `build/`:

```bash
PYTHONPATH=$USD/lib/python3.13/site-packages python3 tools/perf/make_stages.py $PERF/stages
```

```bash
PXR_PLUGINPATH_NAME=$USD/plugin/usd python3 tools/perf/run_baseline.py --stages $PERF/stages --out $PERF/offscreen --runs 3 --platform offscreen
```

```bash
PXR_PLUGINPATH_NAME=$USD/plugin/usd python3 tools/perf/run_baseline.py --stages $PERF/stages --out $PERF/cocoa --runs 3 --platform cocoa --skip "select all (Selection > All)|select all, Outliner expanded"
```

The offscreen matrix takes about 35 minutes, the on-screen one about 90 (the instancing
deletes are most of both). The baseline ran the three other stages on screen without `--skip`. Compare with §4;
once item 3 is fixed, drop the `--skip`.
