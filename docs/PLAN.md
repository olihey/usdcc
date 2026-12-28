# usdcc — Project Plan

*Living document — keep this updated as decisions are made and milestones complete. Last updated: 2026-11-15.*

## 1. Overview

Cross-platform C++20 digital content creation (DCC) tool that manages multiple scenes
via OpenUSD stages and displays them through Hydra viewports.

## 2. Technical Requirements

- C++20
- Scripting via Python, both embedded in the app and for plugins
- UI: Qt6
- Python bindings for UI (Qt) use Shiboken6
- Python bindings for OpenUSD data use `pxr_boost::python` (bundled with OpenUSD)
- Python bindings for other C++ classes use pybind11
- vcpkg as package manager, added as a git submodule at `external/vcpkg`
- CMake build system
- Plugin system supporting both C++ and Python extensions
- Full undo/redo support

## 3. Repository Layout

```
docs/
  PLAN.md
  changelog.md
CMakeLists.txt
external/vcpkg/
src/
  cpp/
    core/
    ui/
    usd/
    tools/
  python/
    (mirrors src/cpp structure: usdcc.core, usdcc.ui, usdcc.usd, usdcc.tools)
  plugins/
test_data/
readme.md
```

## 4. Architecture Guidelines

- Python modules mirror the C++ namespace/folder structure: `usdcc.core`, `usdcc.ui`, `usdcc.usd`, `usdcc.tools`.
- The app is a `QMainWindow` using Qt Advanced Docking System (ADS) for its central widget.
- **DockPanel** — what every panel inside the ADS docking area has (content, options, busy, tab menu, maximizing). `ViewPanel` adds a stage; `SidePanel` has none.
- **SidePanel** — base class for panels without a stage, one of each. Inside the ADS docking area too: docked or tabbed like any panel, or collapsed to a tab at a window edge (ADS's auto-hide). Exposed to Python.
  - `LogPanel` — application logs with filter/search.
  - `ScriptEditorSidePanel` — Python script editor with syntax highlighting and load/save.
  - `USDASidePanel` — shows/edits a selected layer as USDA text; edits are applied explicitly (not live) via a button.
- **ViewPanel** — base class for panels living inside the ADS docking area. Exposed to Python, subclassable from both Python and C++. Every `ViewPanel` can switch between currently loaded USD stages via a dropdown.
  - `ViewportViewPanel` — Hydra viewport; 3D navigation; switches between available Hydra render delegates.
  - `OutlinerViewPanel` — tree view of the USD stage; rename, disable, select, reorder prims.
  - `AttributesViewPanel` — shows/edits USD attributes of the selected prim, supporting all USD attribute types.
- **Tools** — operate on gizmos in the viewport and modify the selected prims.
  - `SelectTool`, `MoveTool` (translate gizmo: axis/plane/free), `RotateTool`, `ScaleTool`.
- **Dialogs**
  - Settings dialog for persistent application settings.
  - Info dialog listing third-party libraries (name, version, license) and all registered USD extensions.
- Build: `USD_INSTALL` (or similar) must be a CMake parameter so the build can target a custom OpenUSD build.
- A `deploy` CMake target must produce a self-contained, launchable package folder, including the required files from the OpenUSD build tree.

## 5. Open Questions & Assumptions

These aren't blocking, but each has a real cost if decided implicitly. Flagging them
so a deliberate choice gets made instead of an accidental one.

| # | Question | Assumption used for planning below |
|---|----------|-------------------------------------|
| 1 | Target OS/platforms (Windows only? + Linux? + macOS?) | Windows + Linux, macOS on Apple Silicon ([MACOS.md](MACOS.md)) |
| 2 | Minimum/pinned versions: OpenUSD, Qt6, Python, C++ compiler | Qt 6.11.1 (vcpkg baseline), Python 3.13 (3.12 until 2026-11-17, docs/CI.md §2.1), MSVC 2022 pinned via M0; OpenUSD 26.11 now in use: Pixar's v26.11.1 since 2026-12-18 (docs/CI.md §2), a from-source build, not vcpkg's Python-less `usd` port — see §6 item 11. Moving 26.8 → 26.11 needed `QT_NO_KEYWORDS` (oneTBB's `event::emit()` collides with Qt's `emit` macro) and an explicit `<pxr/usd/usd/stage.h>` include where `UsdStage` was only reached transitively |
| 3 | Project license, and how third-party license compliance is tracked for the Info dialog | Decided: BSD-3-Clause (`LICENSE`). Third-party compliance is planned in docs/RELEASE.md §6: the release zip ships every dependency's licence and NOTICE files in `licenses/`, and the LGPL libraries' sources are linked from the release |
| 4 | Plugin manifest/discovery format, versioning & compatibility policy, sandboxing for Python plugins | Answered in docs/done/PLUGINS.md (no sandbox) |
| 5 | Threading model: does stage loading / Hydra render run off the UI thread? | Assume async loading + render thread; confirm during M2/M3 |
| 6 | Undo granularity: is a single `QUndoStack` shared across all stages, or one per stage/session? | Assume one stack per open stage/session; confirm during M6 |
| 7 | Scope of "full undo support" — does it cover script-driven edits from the Script Editor panel and plugin actions, or only UI-driven edits? | Assume it must cover all mutation paths (UI, scripting, plugins) |
| 8 | Multi-stage model: are stages fully independent documents, or can they reference/compose each other in one session? | Assume independent documents, each with its own `pxr.Usd.Stage` and undo stack |
| 9 | Import/export of non-USD formats (FBX, Alembic, glTF, etc.) — in scope at all? | Import is in scope (requested 2026-11-29): planned in docs/done/MESH_IMPORT.md, through the file format plugins that ship, with dropping files planned in docs/done/FILE_DROP.md. Blender files through `bpy` in a worker process: docs/planned/BLENDER_IMPORT.md. Export stays out of scope beyond what docs/planned/STAGE_WEB_VIEWER.md needs |
| 10 | Where does the app's PySide6/Shiboken6 come from — a from-source build against vcpkg's own Qt (required today, see §6 item 11) or something else once M11 packaging needs a repeatable, CI-friendly answer? | Assume the from-source build (`tools/build_pyside.py`) stays the approach; revisit if it proves too slow/fragile for CI |
| 11 | **Resolved (M2).** `StageManager` (bound via pybind11) needs to hand out/accept the same `UsdStage` objects OpenUSD's own `pxr_boost::python` bindings produce. A custom pybind11 `type_caster<UsdStageRefPtr>` bridging via each framework's `PyObject*`/`.ptr()`/`extract<>()` escape hatch was built and round-tripped a stage's *identity* correctly, but calling unrelated `pxr_boost::python` APIs afterward (e.g. `stage.GetPrimAtPath` with a `Sdf.Path` argument) started failing argument-matching — confirmed via a minimal repro, not a fluke. USD's boost::python fork lives under `pxrInternal_v..._pxrReserved__::pxr_boost`: explicitly internal/reserved, not designed for cross-DLL use by third-party extensions. | Resolved differently: every stage opened through `StageManager` is registered in `UsdUtilsStageCache::Get()` (USD's own shared, process-wide cache, designed for exactly this cross-context handoff); only the plain-integer cache id crosses the pybind11 boundary, and Python retrieves the real stage via `UsdUtils.StageCache.Get().Find(Usd.StageCache.Id.FromLongInt(id))` — USD's own, already-correct bindings. No custom caster needed or used in the shipped code. |

## 6. Suggested Improvements

Beyond fixing the typos in the original draft (done above), the spec is missing several
things that will bite later if not addressed early:

1. **Testing strategy** — no mention of unit/integration tests. Recommend GoogleTest for
   C++ and `pytest` for Python bindings, plus a smoke test that opens a stage headlessly
   in CI. Add this as its own workstream (see §8) rather than bolting it on per-milestone.
2. **CI/CD** — cross-platform build matrix (at minimum Windows + Linux), vcpkg cache,
   and artifact upload of the `deploy` target output. Needed as soon as M0 lands so
   later milestones don't regress silently. Planned in [CI.md](CI.md): Windows first,
   on GitHub-hosted runners, with OpenUSD built once and published as a Release asset.
3. **Coding standards** — a `.clang-format`/`.clang-tidy` config and a short C++/Python
   style guide (naming conventions for the `usdcc.*` mirror, header layout, error handling
   convention — exceptions vs. status codes at the C++/Python boundary).
4. **Plugin API contract** — the spec says "plugin system for C++ and Python extensions"
   but not the discovery mechanism, manifest schema, lifecycle hooks, or ABI/version
   compatibility policy. This is a project in itself and should be designed explicitly
   (M9) rather than emerging ad hoc from whatever the first plugin needs.
5. **Undo architecture** — recommend basing it on USD's own change-notification system
   (`Tf` notices / `SdfLayer` change blocks) feeding into Qt's `QUndoStack`/`QUndoCommand`,
   so edits from any source (UI, scripting, plugins) produce commands uniformly instead
   of each panel inventing its own undo path.
6. **Stage/session management** — introduce an explicit `StageManager` (or `Session`)
   concept now, since almost every panel depends on "the set of currently loaded stages."
   Otherwise each `ViewPanel` subclass reinvents stage tracking.
7. **Logging framework** — `LogPanel` implies a structured logging backend (levels,
   categories, filtering) shared by C++ and Python. Worth picking one early
   (e.g. `spdlog` + a Python logging bridge) since every subsystem will emit into it.
8. **Performance targets** — no stated scale (prim count, stage file size) the viewport
   and outliner need to handle smoothly. Worth setting a rough target before M3/M4 so
   render-delegate and outliner-model choices aren't revisited later.
9. **Crash/error handling policy** — should a plugin crash or a bad script take down the
   whole app? Recommend isolating Python plugin execution enough that scripting errors
   surface in `LogPanel` without corrupting undo state or crashing the process.
10. **Docs beyond the plan** — the layout lists `docs/changelog.md` but nothing for
    architecture notes or a plugin-author guide. Recommend adding
    `docs/ARCHITECTURE.md` and `docs/PLUGIN_SDK.md` once M1/M9 stabilize their shapes.
11. **PySide6/Shiboken6 must be built from source against vcpkg's Qt** — discovered while
    wiring up M1's Python bindings: a pip-installed PySide6 ships its own, independently
    compiled Qt binaries, and loading those alongside vcpkg's Qt in one process causes
    intermittent `DLL load failed` crashes (Windows resolves a same-named DLL to whichever
    copy loaded first, not necessarily the one usdcc's C++ was compiled against). There's
    no reliable way to bind vcpkg-Qt-derived classes for pip-PySide6 as a result.
    `tools/build_pyside.py` builds PySide6/Shiboken6 from source against the same vcpkg
    Qt; this needs to become a real dependency step (M0/CI, and M11 packaging) rather than
    a one-off local workaround. See §5 item 10.
12. **Resolved: Hydra-in-Qt viewport embedding had two separate bugs — geometric pixel
    corruption (fixed by switching embedding approach) and all-black shading (fixed by an
    explicit `glClear()`).** Discovered while building M3's `HydraViewportWidget` (a
    `QOpenGLWidget`): camera/projection math, render-viewport sizing, and render-delegate
    enumeration/switching were all confirmed correct (pixel-perfect, camera-tracking
    silhouettes; both `HdStormRendererPlugin` and `HdEmbreeRendererPlugin` enumerate and
    switch cleanly) — but the shaded pixels inside those silhouettes were corrupted: a fine
    colored-static pattern, identical between Storm and Embree, unaffected by
    `SetRenderBufferSize`, `GL_POLYGON_STIPPLE`/`GL_STENCIL_TEST` state, or waiting for
    convergence.
    **Fix #1, per the user's direction to try an alternative embedding**: `QOpenGLWidget`
    renders into an offscreen FBO that Qt then composites into the widget backing store —
    that indirection was corrupting Hydra's output. Rebuilding the viewport as
    `HydraViewportWindow : public QWindow` (its own `QOpenGLContext`, calling
    `swapBuffers()` directly, embedded into the widget tree via
    `QWidget::createWindowContainer()`) made the corruption disappear completely. One
    necessary fix found along the way: `QSurfaceFormat` must request `CompatibilityProfile`,
    not `CoreProfile` — Storm's `HgiGL_ScopedStateHolder` queries/pushes legacy GL state
    that doesn't exist in Core and raises `GL error: invalid enum` there.
    **Fix #2**: after the `QWindow` switch, shaded geometry rendered solid black — even with
    lighting disabled and even with a hard `overrideColor`, ruling out lighting/material
    specifically. Root cause found by reading `HgiInteropOpenGL::CompositeToInterop`'s
    actual source (`pxr/imaging/hgiInterop/opengl.cpp`): it composites Hydra's rendered
    color+depth "over the application's framebuffer contents" using premultiplied-alpha
    blending plus a `GL_LEQUAL` depth test against *our* depth buffer — i.e. it assumes the
    caller already cleared color and depth before calling `Render()`. `HydraViewportWindow`
    never did (a raw `QWindow`+`QOpenGLContext`, unlike `QOpenGLWidget`, has no framework
    doing this automatically). An explicit `glClear(GL_COLOR_BUFFER_BIT |
    GL_DEPTH_BUFFER_BIT)` before `Render()` on every frame fixed it completely — confirmed
    both by the user directly (live screenshots of both Storm and Embree showing the correct
    red cube/blue sphere with proper shading) and independently on this end.
    **What this also explains**: earlier in this investigation, automated screenshots of
    the same code/scene sometimes showed correct colors and sometimes solid black, which
    was chalked up to "unreliable capture tooling" at the time. In hindsight this was very
    likely the real, uncleared-depth-buffer bug manifesting inconsistently (its outcome
    depends on whatever undefined memory the depth buffer happened to contain from a
    previous frame/process) rather than a capture artifact — worth remembering: intermittent
    results are more often a real race/uninitialized-state bug than a broken test harness.
    **Loose end**: `HgiInteropOpenGL`/`HgiGLTexture` GL errors ("invalid operation",
    `glGetError()` verification failures) still appear in the log at every frame/teardown
    even though rendering is now visibly correct — cosmetic-only so far (no visible
    artifacts, no crashes across extended runs), but worth investigating if it ever proves
    otherwise. See §9 status.
13. **`MainWindow`'s saved dock layout must only be restored after every panel for the
    session exists.** Surfaced when M3 added `ViewportViewPanel` in `main.cpp` *after*
    `MainWindow`'s constructor had already run — and that constructor called
    `restoreLayout()` on itself, before Viewport existed. Applying a saved ADS state
    (captured in a *previous* run, once Viewport existed) against a dock manager that
    currently only knows about the M1 stand-ins left ADS's internal layout state
    inconsistent, and the Viewport panel added moments later simply didn't appear at all
    (not corrupted-looking — entirely absent from the UI) until the registry key
    (`HKCU\Software\usdcc\usdcc`) was cleared by hand. Fixed by moving `restoreLayout()` out
    of the constructor into a public method the composition root calls once, after every
    panel (stand-ins and USD-dependent ones alike) has been added — confirmed fixed across
    repeated runs with no manual reset needed. Relevant again for M4 (`OutlinerViewPanel`,
    `AttributesViewPanel`): any future panel added after `MainWindow` is constructed needs
    to exist before `restoreLayout()` is called, same as `ViewportViewPanel`.
    Also switched saved-layout storage from `QSettings`' native format (the Windows
    registry) to a plain INI file at `%LOCALAPPDATA%\usdcc\usdcc.ini`
    (`QStandardPaths::AppConfigLocation`), so a stale/incompatible saved layout — a routine
    occurrence during active development, as above — can be found and deleted by hand
    without hunting through regedit.
14. **M4 design decisions.** Selection is shared per-*stage* rather than globally, since a
    stage can be open in several panels/viewports at once (the established M3 pattern):
    `StageManager` keys a `std::map<long /*stage cache id*/, std::vector<SdfPath>>` and
    emits `selectionChanged(stage, paths)`; each panel's tree/table selection syncs
    bidirectionally against it, guarded by a `bool m_updatingSelection` flag to prevent
    signal feedback loops. `OutlinerViewPanel` is a custom `UsdPrimTreeModel`
    (`QAbstractItemModel`) built with `UsdPrim::GetFilteredChildren(UsdPrimAllPrimsPredicate)`
    so inactive prims are shown (grayed out, italic) and toggleable rather than hidden;
    renaming goes through `pxr::UsdNamespaceEditor` (`RenamePrim` + `ApplyEdits`), which
    handles relationship/connection path fixups automatically; reordering authors a
    "reorder nameChildren" opinion via `SdfPrimSpec::SetNameChildrenOrder` on the parent's
    edit-target spec (creating one via `UsdStage::OverridePrim` first if the parent has none
    there yet) — this is the composition-aware way to reorder siblings, as opposed to moving
    specs between layers. Both the rename and the checkbox-driven active/inactive toggle
    call the model's full `beginResetModel()/endResetModel()` rather than incremental
    updates (simpler given USD's own composition machinery does the real work) — the
    trade-off is that this invalidates every previously-held `QModelIndex`, which must be
    re-fetched afterward. (Since replaced: change notices now update only the resynced
    subtrees, `UsdPrimTreeModel::resync()`, so the Outliner keeps its rows, expansion and
    selection elsewhere and scales to 100k+ prims.) `AttributesViewPanel` dispatches attribute get/set by the
    attribute's underlying C++ type via `pxr::TfType::Find<T>()` compared against
    `attr.GetTypeName().GetType()` (so role variants like `Color3f`/`Vector3f`/`Point3f`,
    which all share the `GfVec3f` C++ representation, are handled uniformly); `Gf` vector
    types support `operator<<` but not `operator>>`, so parsing typed-in text uses a small
    manual `parseNumberList()` helper instead of stream extraction. Known gap: array,
    matrix, and asset-path attributes aren't covered by the dispatcher yet and display
    read-only. All three new panels live in the `usdcc_usd_ui` CMake target (renamed from
    `usdcc_usd_viewport` now that it hosts more than just the viewport panel).
15. **M5 design decisions.** `usdcc::tools::Tool` (base for `SelectTool`/`MoveTool`/
    `RotateTool`/`ScaleTool`) lives in a new `usdcc_tools` static library kept deliberately
    free of Qt/GL: a `GizmoGeometry` struct (world-space line/triangle lists) is the only
    output a Tool produces for drawing, and a `ToolContext` (stage, selection, camera
    matrices, a `pickPrim` callback) is the only input it needs — `HydraViewportWindow`
    owns one instance of each tool, is the only place that touches GL or USD's picking API,
    and turns `GizmoGeometry` into actual draw calls. Click-to-select uses Hydra's own GPU
    picking (`UsdImagingGLEngine::TestIntersection` with a `GfFrustum::ComputeNarrowedFrustum`
    around the click point, resolve mode `HdxPickResolveModeTokens->resolveNearestToCamera`)
    rather than a manual ray-cast — the same mechanism `usdview` itself uses. Gizmo geometry
    is drawn as legacy (fixed-function) immediate-mode GL (`QOpenGLFunctions_1_1`, obtained
    via Qt6's `QOpenGLVersionFunctionsFactory::get<T>()` — Qt5's `QOpenGLContext::
    versionFunctions<T>()` template method no longer exists in Qt6) directly into the same
    already-Storm-composited framebuffer, with depth testing disabled so handles stay
    grabbable from behind geometry; this piggybacks on the `CompatibilityProfile` context M3
    already required for Storm, so it adds no new platform constraint. Handle hit-testing is
    screen-space (project each handle's world-space geometry to NDC via the same
    `viewMatrix * projMatrix` used for rendering, then measure 2D distance to the click point)
    rather than full 3D ray-vs-primitive math — simpler and robust, at the cost of the
    picked handle being whichever screen-space geometry is nearest even if another handle is
    genuinely closer in 3D (not visually distinguishable to the user in practice). Axis- and
    plane-constrained dragging use `GfFindClosestPoints(ray, GfLine)` and `GfRay::Intersect
    (GfPlane)` respectively — both are ready-made USD `Gf` utilities, no custom geometry math
    needed. `TransformGizmoTool::getOrCreateOp()` re-sorts a prim's xformOps into canonical
    translate/rotate/scale order whenever it has to add a new one, but only when every
    existing op is one of those three known types — a stack already containing a matrix or
    orient op is left alone rather than risking corrupting an ordering this code doesn't
    understand. (`RotateTool` first drove one `rotateXYZ` Euler component per ring, which was
    only right for a single-axis rotation; item 29 made it exact.) Multi-prim gizmo editing
    is also out of scope —
    with more than one prim selected, the gizmo tools draw nothing and don't handle mouse
    events. Gizmo-driven edits mutate the stage directly rather than going through an undo
    command, same as the rename/reorder/attribute-edit paths M4 already shipped without one —
    M6 (Undo/Redo) is the milestone that has to retrofit all of these uniformly.
16. **Fixed: the viewport's "Stage:" combo didn't actually switch stages once more than one
    was open.** `UsdImagingGLEngine` only populates its scene index/delegate from a stage
    once per engine instance (an internal `_isPopulated` flag in
    `usdImaging/usdImagingGL/engine.cpp`, set on the first `Render()`/`PrepareBatch()` call
    and never cleared again except by `SetRendererPlugin()` switching to a genuinely
    different plugin, which tears down and rebuilds the whole engine as a side effect) — so
    every later `Render()` call kept showing the first stage's content regardless of which
    stage's root prim `HydraViewportWindow` actually passed in. There's no public API to
    force a re-population directly. Fixed by having `HydraViewportWindow::setStage()`
    recreate the engine (mirroring what `SetRendererPlugin()` does internally) whenever the
    stage actually changes, restoring whichever renderer plugin was already selected
    afterward so switching stages doesn't reset that choice back to the default. Verified by
    opening two visually distinct stages and confirming the combo switch changes the
    rendered content (screenshots before/after).
17. **Fixed: the Move/Rotate/Scale gizmos were always drawn/dragged along pure world axes,
    ignoring the selected prim's own rotation.** `TransformGizmoTool` previously used the
    literal world unit vectors `(1,0,0)`/`(0,1,0)`/`(0,0,1)` for every axis, plane normal, and
    ring — correct for an unrotated prim, but visibly wrong once the prim (or an ancestor)
    carried a rotation, since the handles no longer lined up with the object's actual edges.
    Fixed by adding `TransformGizmoTool::GizmoFrame` (origin + X/Y/Z axes, all in world space):
    the axes come from `ComputeLocalToWorldTransform()` via `TransformDir()` on each unit
    basis vector — that picks out the corresponding row of the matrix, i.e. the world-space
    direction of the prim's own local axis, with scale normalized back out so a scaled prim
    doesn't skew the gizmo or its drag math. `MoveTool`/`RotateTool`/`ScaleTool` all switched
    from the old `gizmoOrigin()` + hardcoded axes to `gizmoFrame()` throughout (drawing, hit
    testing, and the axis/plane drag math alike); `gizmoOrigin()` itself was deleted as dead
    code once nothing called it anymore. The `RotateTool` header comment was reworded to
    match: rings are now drawn along the prim's own current axes rather than literal world
    axes, so the existing single-axis-only limitation (documented there) applies to whichever
    axis is currently non-zero, not specifically "world-aligned" rotation. Verified with a
    prim under a 45°-rotated parent: the gizmo's arrows now visibly track the rotated cube's
    edges instead of staying screen-axis-aligned (screenshot).
18. **Fixed: Alt+drag camera orbit didn't work while the Select tool was active (but worked
    fine with Move/Rotate/Scale).** `HydraViewportWindow::mousePressEvent()` had no explicit
    Alt-modifier check at all — it always gave the active tool first refusal on a left-button
    press and only fell back to orbiting when the tool reported `handled = false`. That
    fallback happened to coincide with Alt-drag for Move/Rotate/Scale, since their
    `mousePress()` only reports `handled` when a gizmo handle is actually under the cursor
    (which an arbitrary Alt-drag rarely is). `SelectTool::mousePress()`, however, always
    reports `handled = true` — a click always resolves to "select this" or "select nothing" —
    so it permanently latched `m_dragging` and orbiting could never engage, Alt or not. Fixed
    by checking `Qt::AltModifier` explicitly in `mousePressEvent()`: Alt+left-drag now always
    orbits and skips tool dispatch entirely, regardless of which tool is active — which also
    hardens Move/Rotate/Scale against the latent case of Alt-dragging directly over a gizmo
    handle (previously would have wrongly grabbed the handle instead of orbiting). Verified via
    synthetic mouse events sent to the real `HydraViewportWindow` with the Select tool active:
    an Alt-drag changed the camera's yaw/pitch as expected, while a plain (non-Alt) drag left
    the camera untouched (still consumed as a selection action, confirming no regression).
19. **Fixed: a Debug configuration build failed to link, with two separate
    `LNK1104: cannot open file '...'` errors.** Both are the same well-known MSVC/CPython
    issue (pyconfig.h auto-embeds `#pragma comment(lib,"pythonXY(_d).lib")` into any object
    file that includes `Python.h` while `_DEBUG` is defined) surfacing in two different places,
    root-caused by reading the actual embedded linker directives with
    `dumpbin /directives` (run via PowerShell — Git Bash mangles `/`-prefixed flags into bogus
    paths, which silently broke the first several attempts) rather than guessing from headers:
    - `usdcc_ui_python` (the Shiboken6/PySide6 bindings module) failed needing
      `python312_d.lib`. Its generated wrapper `.cpp` files (regenerated by shiboken6 at build
      time, not something usdcc's own code controls) include shiboken6's `sbkpython.h`, which
      `#include`s `Python.h` with no protection at all — unlike pybind11's own equivalent
      wrapper, which explicitly undefs `_DEBUG` around its include for exactly this reason (see
      `pybind11/conduit/wrap_include_python_h.h`). A pip-installed PySide6/shiboken6 only ships
      release-mode Python Stable-ABI stub libraries (`pyside6.abi3.lib`/`shiboken6.abi3.lib`,
      already linked and sufficient on their own — they resolve dynamically against whatever
      `python3*.dll` is loaded at runtime), so the debug-suffixed import library plain
      `pip install python`/python.org installs don't ship was never going to exist. Fixed with
      `/NODEFAULTLIB:python<version>_d.lib` on the `usdcc_ui_python` target (Debug config only),
      derived dynamically from the same interpreter probe already used to locate
      shiboken6/PySide6 (see `src/cpp/ui/python/CMakeLists.txt`) — this only suppresses that one
      specific embedded request, leaving every explicitly-linked library untouched.
    - `usdcc` (the app executable) then failed needing plain `python312.lib`, i.e. the same
      pragma but for the *release*-named variant, and unconditionally — `dumpbin /directives`
      showed it embedded in every USD-header-including object file across
      `usdcc_tools`/`usdcc_usd`/`usdcc_usd_ui`, in both Debug *and* Release builds alike (USD's
      own headers apply this same "never require a debug-suffixed Python" wrapper, but do it
      regardless of the *consumer's* own build config — always requesting the release name).
      Release/RelWithDebInfo builds never noticed only because `usdcc_usd_python`'s own
      CMakeLists.txt (see milestone M2) already explicitly links the exact same file by full
      path for unrelated reasons, which happens to also satisfy every other target's bare
      request for it; `usdcc` itself never linked it at all, and USD's own lib dirs (the only
      ones on its search path) don't contain a copy. Fixed by explicitly linking
      `${Python3_LIBRARY}` — the same system-Python path `find_package(USD)` already resolved
      via `pxrConfig.cmake` — onto the `usdcc` target too, mirroring the pattern already
      working in `usdcc_usd_python`. Verified with clean Debug and RelWithDebInfo rebuilds from
      a reconfigure, plus launching the resulting Debug `usdcc.exe` and confirming it stays
      running rather than exiting immediately.
20. **Fixed: `StageManager` (in the non-UI `usdcc_usd` target) violated the "Qt only in UI
    classes" architecture rule.** An audit across `usdcc_core`, `usdcc_tools`, and the non-UI
    part of `usdcc_usd` found those clean except for `StageManager` itself: it inherited
    `QObject`, used `Q_OBJECT`/Qt signals/`emit`, and took `QString` parameters — forcing
    `usdcc_usd` to publicly link `Qt6::Core` (and, transitively, its Python bindings module,
    `usdcc_usd_python`, to depend on Qt at all despite never using it — the very thing that
    target's own CMakeLists.txt comment already flagged as worth avoiding for
    `usdcc_usd_ui`/Qt Widgets, just not carried through to Qt6::Core/QObject itself). Fixed by:
    - Adding `usdcc::core::Signal<Args...>` (`src/cpp/core/include/usdcc/core/signal.h`): a
      small, header-only, Qt-free multicast delegate. `connect()` returns a move-only
      `Connection` that disconnects on destruction (or explicitly) — the same safety
      `QObject`'s automatic disconnect-on-destroy provides, without requiring either side to
      derive from `QObject`. Internally, callback storage lives behind a `shared_ptr`/`weak_ptr`
      pair specifically so destruction order between the `Signal` and an outstanding
      `Connection` can't dangle either way. (Its internal callback-list field is deliberately
      *not* named `slots`: Qt's `<QObject>` `#define`s that as a bare macro project-wide, and a
      Qt-including translation unit reaching this header afterward silently mangled the
      member — hit and fixed during this change.)
    - Rewriting `StageManager` to drop `QObject`/`Q_OBJECT` entirely, changing
      `openStage(const QString&)` to `openStage(const std::string&)`, and replacing its four
      Qt signals with `usdcc::core::Signal` members of the same name (`stageOpened`,
      `stageClosed`, `currentStageChanged`, `selectionChanged`) fired via `operator()` instead
      of `emit`.
    - Updating every consumer (`ViewportViewPanel`, `OutlinerViewPanel`,
      `AttributesViewPanel`, `main.cpp`, `bindings.cpp`) from `connect(&stageManager,
      &StageManager::stageOpened, this, &Panel::slot)` to `stageManager->stageOpened.connect(...)`,
      storing the returned `Connection` as a panel member so it disconnects automatically
      when the panel is destroyed. `main.cpp`'s two `QString`-passing call sites now do
      `.toStdString()` first.
    - Dropping the now-unnecessary "pybind11 must come first" comment/ordering constraint in
      `bindings.cpp`: that workaround existed solely because `stage_manager.h` used to pull in
      `<QObject>`/`<QString>`, colliding with CPython's own "slots" struct member — moot now
      that `StageManager` doesn't touch Qt at all.
    - Removing `Qt6::Core` from `usdcc_usd`'s `target_link_libraries` in
      `src/cpp/usd/CMakeLists.txt`; `usdcc_usd_ui` (the actual UI target) already links
      `Qt6::Widgets`/`Qt6::OpenGL`, which pull in `Qt6::Core` transitively on their own.

    Verified: clean Debug and RelWithDebInfo rebuilds; `dumpbin /dependents` on the rebuilt
    `usd.pyd` confirms it no longer links any Qt DLL at all (previously transitive via
    `usdcc_usd`); a Python smoke test (`import usdcc.usd`, `open_stage`/`close_stage`/
    `stage_cache_ids`) still works correctly. Signal/Connection correctness was verified with a
    temporary test harness in `main.cpp` (since removed): direct connect/fire/disconnect
    semantics, all three real panels' combo boxes updating correctly when a second stage opens
    (proving the new mechanism actually reaches real UI code), and — the specific safety
    property being replaced — that destroying a panel while `StageManager` stays alive doesn't
    crash on the next signal it fires.

    That same harness also surfaced an unrelated, pre-existing bug: rapidly closing a stage
    while a `HydraViewportWindow` is showing it (i.e. calling `StageManager::closeStage()`
    synchronously, back-to-back with other work, rather than paced by real UI clicks) can
    crash with `STATUS_HEAP_CORRUPTION` inside `HydraViewportWindow`'s stage-change/engine-
    recreation path (see item 16). Bisection confirmed this reproduces independent of every
    piece of today's Qt-removal change (isolated `Signal`/`Connection` use, `StageManager`
    open/close, and panel construction/destruction each individually check out clean); it's
    specifically triggered by the compound sequence exercising the viewport's engine
    recreation without the pacing normal UI interaction provides. Not investigated further
    here — flagged for a separate pass.
21. **Added `usdcc::usd::Stage`, wrapping each `UsdStageRefPtr` StageManager tracks.** Until
    now, `StageManager` stored stages as a plain `std::vector<UsdStageRefPtr>` with a *second*,
    parallel `std::map<long, std::vector<SdfPath>>` (keyed by cache id) tracking each one's
    selection — the only piece of usdcc-specific per-stage state that existed. Adding a second
    piece of per-stage state (e.g. a future per-stage render setting) would have meant another
    parallel cache-id-keyed map. `Stage` (`src/cpp/usd/include/usdcc/usd/stage.h`) fixes that by
    giving each stage's usdcc-specific state (currently just `selectedPaths()`, but the point of
    the class is to have one place to grow that) a home directly alongside the `UsdStageRefPtr`
    it belongs to, computing and caching `cacheId()` once at construction (previously
    recomputed via a `UsdUtilsStageCache::Get()` round-trip on every call).

    Chose the full-migration option over keeping `Stage` an internal-only detail: `StageManager`'s
    entire public API (`stages()`, `currentStage()`, `openStage()`/`closeStage()`,
    `findByCacheId()`, `selectedPaths()`/`setSelectedPaths()`, and all four signals) now returns/
    accepts `StageRefPtr` (a `std::shared_ptr<Stage>`, aliased in stage.h) instead of a bare
    `UsdStageRefPtr`. `shared_ptr` rather than a raw `Stage*` deliberately: it preserves the
    exact survival-past-close semantics `UsdStageRefPtr` itself already had (documented on
    `StageManager::closeStage()`) — a ViewPanel holding a `StageRefPtr` keeps the `Stage` (and
    its selection data) alive even after `StageManager::closeStage()` removes it from the
    manager's own list, rather than being left with a dangling pointer.

    `ViewportViewPanel`/`OutlinerViewPanel`/`AttributesViewPanel` (the only other consumers of
    this API) were updated accordingly — their `m_stage` members are now `StageRefPtr`, and
    every direct USD API call on them (`GetRootLayer()`, `GetPrimAtPath()`, `GetEditTarget()`,
    etc.) goes through the new `.usdStage()` accessor. Deliberately *not* touched:
    `HydraViewportWindow::setStage()` and `UsdPrimTreeModel::setStage()` — both are lower-level,
    StageManager-agnostic classes that only ever needed a raw `UsdStageRefPtr` in the first
    place, so the panels translate at the boundary (`m_viewport->setStage(m_stage ?
    m_stage->usdStage() : nullptr)`) rather than teaching those classes about `Stage` too.

    `StageManager::stageCacheId(stage)` (the single-stage overload) was removed entirely — now
    that `cacheId()` lives on `Stage` itself, `stage->cacheId()` replaces it directly at every
    call site (bindings.cpp included); `stageCacheIds()` (the all-open-stages plural) stays, now
    implemented as a one-line loop over `stage->cacheId()`.

    Verified: clean Debug and RelWithDebInfo rebuilds, and a temporary test harness in
    `main.cpp` (since removed) confirming two independently-opened stages get distinct `Stage`
    objects and cache ids, `setSelectedPaths`/`selectedPaths` round-trip correctly through
    `Stage`, and — the specific behavior this design was chosen to preserve — that a
    `StageRefPtr` held past `StageManager::closeStage()` keeps its `Stage` (selection data
    included) alive and readable even though `findByCacheId()` no longer finds it. That test
    deliberately never touched the stage the viewport was actively displaying, to avoid
    retriggering the unrelated crash noted in item 20.
22. **`ViewPanel`: mandatory Stage association.** `docs/PLAN.md`'s own Architecture Guidelines
    (§4) always described the intended design — "Every ViewPanel can switch between currently
    loaded USD stages via a dropdown" — but `usdcc::ui::ViewPanel` itself never implemented it;
    instead, "stage awareness" (a `StageManager*`, a `StageRefPtr`, a "Stage:" combo box, and the
    open/close/selection signal wiring) was independently duplicated across all three concrete
    panels. Per explicit direction, this became a real, enforced property of `ViewPanel` itself:
    every `ViewPanel` always has an associated `Stage` (never null — no "no stage selected"
    state), with `setStage()`/`currentStage()` to change/query it, and — since a panel can no
    longer fall back to "no stage" — any panel showing a stage that gets closed now closes
    itself too.

    `ViewPanel` gained: a `StageManager* stageManager()` / `StageRefPtr currentStage()` pair
    (both set at construction, non-null by documented precondition — no runtime assert,
    matching `Stage`'s own constructor precedent); `void setStage(StageRefPtr)` (no-ops if null
    or unchanged, resyncs the combo, calls the new `protected virtual onStageChanged()` hook
    subclasses override); a `protected QComboBox* stageCombo()` (created parent-less at
    construction — `QLayout::addWidget()` reparents it automatically into whichever toolbar
    layout a subclass builds); and `protected void refreshStageCombo()`, which subclasses still
    call as the last line of their own constructor (unchanged from before) rather than the base
    constructor calling it — a virtual call from `ViewPanel`'s own constructor would dispatch to
    `ViewPanel`'s own `onStageChanged()`, not a subclass override, since the derived part of the
    object doesn't exist yet. `stageOpened`/`stageClosed` are now wired once, in the base
    constructor: the former just calls `refreshStageCombo()`; the latter calls `deleteDockWidget()`
    directly when the closed stage matches this panel's own (confirmed safe to call synchronously
    from within the signal handler — ADS's own implementation already routes it through
    `deleteLater()`). `ViewportViewPanel`/`OutlinerViewPanel`/`AttributesViewPanel` each dropped
    their own now-duplicate members/slots entirely and instead override `onStageChanged()` with
    what their old stage-combo handler used to do.

    `StageManager` gained `createStage()` (wraps `UsdStage::CreateInMemory()` for an anonymous,
    non-file-backed stage — the shared "insert into the cache, wrap in `Stage`, fire
    `stageOpened`" logic moved into a private `registerStage()` both `openStage()` and
    `createStage()` call), used by `main.cpp`'s new startup order: since a `ViewPanel` can never
    be constructed without a stage, `main.cpp` now resolves one (the CLI-arg stage if given and
    it opens successfully, else a fresh empty one via `createStage()` — matching common DCC
    "Untitled" startup UX) *before* constructing `ViewportViewPanel`/`OutlinerViewPanel`/
    `AttributesViewPanel`, reversing the previous order.

    Three acknowledged consequences, confirmed before starting:
    - **USD is now a hard, unconditional requirement — if it's missing, nothing compiles.**
      `ViewPanel` unconditionally needs `usdcc::usd::Stage`/`StageManager`, so top-level
      `CMakeLists.txt`'s `find_package(USD)` became `find_package(USD REQUIRED)` — retiring
      milestone M0's "app shell builds standalone before M2" property (see that milestone's
      status row below). Every other conditional this made moot was removed too, rather than
      left as dead-but-harmless scaffolding: `src/cpp/usd/CMakeLists.txt` and
      `src/cpp/tools/CMakeLists.txt`'s `if(USD_FOUND)/else()` placeholder-target branches (and
      the now-orphaned placeholder headers they built, `usdcc/usd/usd.h` and
      `usdcc/tools/tools.h`, deleted); the `USDCC_USD_AVAILABLE` compile definition and every
      `#ifdef USDCC_USD_AVAILABLE` guard in `main.cpp`; and `src/cpp/app/CMakeLists.txt`'s
      `if(TARGET usdcc_usd_ui)`/`if(WIN32 AND USD_INSTALL)` guards (both now unconditionally
      true). There is no longer any code path, in CMake or C++, that treats USD as optional.
    - **`ViewPanel` is no longer exposed to Python.** Its only C++ constructor now requires
      `usdcc::usd::StageManager*`/`StageRefPtr` — pybind11 types (`src/cpp/usd/python/
      bindings.cpp`) with no bridge to the Shiboken6 pipeline `usdcc_ui`'s Python bindings use;
      there's no existing mechanism in this repo connecting the two, and building one is a
      separate, much larger feature. `ViewPanel` was removed from `bindings.h`/`typesystem.xml`/
      the Shiboken `CMakeLists.txt`'s generated-sources and DEPENDS lists/`src/python/usdcc/
      __init__.py`'s re-export — only `SidePanel` remains Python-exposed, a regression from the
      previously-verified "ViewPanel is Python-subclassable" state (see milestone M1's status
      row below).
    - **If the last open `Stage` closes, all panels showing it self-close** — potentially all
      three fixed ones at once, leaving zero dock widgets with no in-app way to spawn new ones
      (File > Open only calls `stageManager.openStage()`; nothing today reconstructs panels for
      a freshly-opened stage). Not fixed here — flagged as a follow-up ("File > New Viewport"-
      style action, or auto-recreating a default panel set on the next `stageOpened` when none
      exist).

    Verified: clean Debug and RelWithDebInfo rebuilds; launching with no arguments (empty
    "Untitled" stage) and with a real scene path, both unchanged from before; `usdcc.ui` still
    imports successfully in Python with only `SidePanel` present (confirmed `hasattr(ui,
    "ViewPanel")` is `False`); a temporary test harness in `main.cpp` (since removed) that opened
    a second stage, switched just the Attributes panel to it via `setStage()` while Viewport/
    Outliner stayed on the original stage, then closed that second stage and confirmed (via
    `QPointer`, after letting the event loop process the deferred `deleteLater()`) that the
    Attributes panel was actually destroyed while Viewport/Outliner were untouched.

    **Follow-up: the stage became optional, and File > Close Stage was added.** The app no longer
    starts with an anonymous "Untitled" stage. Without a command-line stage, the panels start
    with none: empty content, and a "No stage" Stage dropdown that stays disabled while no stage
    is open. `ViewPanel::setStage(nullptr)` is now allowed, and `onStageChanged()` overrides
    handle a null stage. Every opened stage is shown in exactly one viewport, which `main.cpp`
    picks and brings to the front. It reuses a viewport with no stage: one on screen first,
    otherwise a closed one, which is reopened. If there is none, it creates a new viewport,
    tabbed next to one on screen or in the centre area if no viewport is on screen. This
    resolves the "no way to spawn panels" consequence above. Other empty panels (Outliner,
    Attributes) switch to the opened stage themselves; viewports opt out of that through
    `ViewPanel::adoptsOpenedStage()`. File > Close Stage lists every open stage. Closing one that visible panels still show
    opens a `CloseStageDialog` (`close_stage_dialog.h`). It offers "Close the panels" or "Switch
    them to:", with a dropdown of Follow Current Stage, the other open stages and "No stage" (no stages for
    File > Close Stage > Close All, shown with more than one stage open). Hidden panels follow the
    choice. Panels that follow the current stage aren't asked about: they stay open and show the
    stage that's current next. A stage closed some other way (e.g. from Python) leaves its panels empty instead of
    closing them. `UndoManager::removeStage()` drops the closed stage's undo stack, which used
    to keep the stage alive.

23. **Fixed: viewport stayed black and Outliner stayed empty after item 22 — and File > Open Stage
    now creates a `ViewportViewPanel` for the opened stage.** Regression from item 22: the base
    `ViewPanel` stores the initial stage in its constructor, so the subclass's
    `refreshStageCombo()` ends in `setStage(sameStage)`, which no-ops on an unchanged stage —
    `onStageChanged()` therefore never ran for the *initial* stage, `HydraViewportWindow` never
    received a stage (its `Render()` call is skipped without one), and `OutlinerViewPanel`'s model
    never got one either. `view_panel.h` already documented the intended contract ("subclasses
    perform their initial setup from `currentStage()` at the end of their own constructor") but
    none of the three did. Fixed by each subclass's constructor ending with an explicit
    `onStageChanged(currentStage())`. Item 22's "launching … unchanged from before" verification
    was only a process-alive check and missed this; **this fix was verified by screenshotting the
    window** (Storm renders the cube/sphere, Outliner shows the prim tree).
    `main.cpp` now connects `stageManager.stageOpened` (after the startup panels exist) to create
    one more `ViewportViewPanel`, tabbed next to the startup viewport. Two ADS constraints shaped
    this: (a) the target dock area is re-queried from the startup viewport at call time, not
    captured, because `restoreLayout()`'s `restoreState()` can replace `CDockAreaWidget`s and a
    captured pointer dangled (reproducible `0xc0000005` crash in `Qt6Core.dll`); (b) an ADS
    dock widget's objectName (defaults to its title) must be unique and is its identity in saved
    layouts, so the startup viewport keeps the stable name `"Viewport"` and later ones get a
    plain title (`Viewport`: a tab never names its stage or says "copy") plus a separate unique objectName (`Viewport-<cacheId>`).
    Two things a future verifier should know: Qt's `AppConfigLocation` on Windows resolves via the
    Known Folder API, so overriding `%LOCALAPPDATA%` does **not** isolate `usdcc.ini` — move the
    file aside to test a clean layout; and `Stop-Process` kills skip `closeEvent`, so test runs
    don't overwrite the saved layout. A one-off run with a clean layout once showed every dock
    widget closed; not reproduced in seven further launches, cause unknown.

24. **Added: dark theme from the "3D DCC with Modern Dark Design" Claude Design project
    (option 1a, "Classic — Blender-style dense workspace").** Style only — the design's layout
    (left tool rail, segmented tool controls, status bar, right-hand property panel) is *not*
    implemented; the existing panels keep their structure and just take on the look. Lives in
    `usdcc_ui` as `usdcc::ui::theme` (`theme.h`/`.cpp`): `apply(QApplication&)` (Fusion style, behind a
    proxy that draws the line-edit clear button as a UI-scaled rounded square + dark `QPalette` + `resources/theme/app.qss`), called from `main.cpp` right after the
    `QApplication`; `applyToDockManager()` (appends `resources/theme/dock.qss`), called from
    `MainWindow`'s constructor right after it creates the `CDockManager`. Design tokens
    (surfaces `#161618/#1a1a1c/#1c1c1e/#141416`, accent `#3d8bfd`, 6/8/10% white hairlines,
    11px type, 20px controls, 3–4px radii) are documented at the top of `app.qss`.
    Three things that aren't obvious: (a) **ADS needs its own pass.** `CDockManager` installs a
    widget-level stylesheet (`focus_highlighting.css`, since `FocusHighlighting` is on) which beats
    the app-wide one, so `dock.qss` is *appended* to the manager's existing sheet using the same
    selectors/specificity (`ads--CDockWidgetTab[focused="true"]` etc.) so it wins while ADS's own
    functional rules stay — this also fixed inactive tab labels being invisible (they used
    `palette(dark)`). (b) **Icons are generated PNGs, not SVG**: the deployed Qt has no SVG
    plugins (`imageformats/qsvg`, `iconengines`), so `image: url(x.svg)` would draw nothing —
    this also means ADS's own stock SVG icons never rendered. `tools/gen_theme_icons.py`
    (stdlib only) regenerates them at 1x/`@2x`. (c) The resources live in a static library, so
    `theme.cpp` calls `Q_INIT_RESOURCE(usdcc_ui)` (outside any namespace) or the linker can drop
    them and the sheets load empty. The viewport background (`kViewportBackground` in
    `hydra_viewport_window.cpp`) is `#1c1c1e`, matching the panels, and the three panels'
    Stage/Renderer/Tool rows are tagged `objectName = "panelToolbar"` for the design's options-bar
    look. Not done: the Inter font (not installed or bundled; the sheet falls back to Segoe UI),
    and letter-spaced uppercase section labels (QSS has no `letter-spacing`/`text-transform`).
    Verified by window screenshots of all three panels, the View menu and the Log dock, in
    RelWithDebInfo; Debug builds and launches.

25. **Prototype: custom title bar (QWindowKit) replacing the OS window frame.** `MainWindow` is
    now frameless; its `menuWidget` is a `TitleBar` (`title_bar.h`/`.cpp`: logo, the window's
    `QMenuBar`, centered title, minimize/maximize/close buttons — plain Qt, no QWindowKit types),
    and a `QWK::WidgetWindowAgent` supplies the native behaviour. QWindowKit is vendored as a git
    submodule at `external/qwindowkit` (vcpkg has no port; upstream `stdware/qwindowkit`,
    which since stdware/qwindowkit#258 has the fix for maximizing through Windows that usdcc
    needed, stdware/qwindowkit#256) and built static,
    Widgets-only, without its system-theme "style agent" via `add_subdirectory` in the top-level
    `CMakeLists.txt`. `MainWindow` registers the title bar as the agent's
    drag area, the menu bar as hit-test-visible, and the logo/buttons as system buttons (which is
    what lets Windows 11 show snap layouts on the maximize button). **API change:** use
    `MainWindow::mainMenuBar()`, never `QMainWindow::menuBar()` — the latter sees the title bar
    isn't a `QMenuBar` and replaces it with an empty one (`main.cpp` and `buildViewMenu()` updated).
    Gotchas found: the menu bar must be re-measured when menus are added after construction
    (`TitleBar` watches `ActionAdded`), and the menu bar's global `min-height: 26px` +
    item padding made items taller than the 26px bar so they were hidden behind its overflow
    button — `app.qss` overrides both for the title bar. Caption-button glyphs are more generated
    PNGs (`tools/gen_theme_icons.py`). **Verified on Windows 11** by driving the real window with
    synthetic mouse input: drag-by-title moves the window exactly, double-click maximizes, the
    maximize button toggles maximize/restore, minimize works, File/View menus open, edges and
    corner resize, and the Hydra viewport (an embedded native `QWindow`) still renders inside the
    frameless window. **Not verified:** the Win11 snap-layout flyout (needs a real hover), macOS
    (traffic-light buttons are hidden-by-`#ifdef` but untested; the bar doesn't reserve space for
    them) and Linux, multi-monitor/mixed-DPI, and ADS *floating* windows — those still get the
    OS frame.

26. **Added: app icon** — three stacked blue layers (front one framed) on a dark rounded tile,
    from a supplied 1024×1024 SVG. The SVG had unfilled template placeholders
    (`{{ground}}`/`{{back}}`/`{{mid}}`/`{{front}}`); colours were chosen from the dark theme
    (`#1c1c1e` / `#1d4f96` / `#2d6fd1` / `#3d8bfd`) and are constants at the top of
    `tools/gen_app_icon.py`. The deployed Qt has no SVG plugin, so that script rasterises the
    geometry itself (including the SVG's stroke-painted-under-fill halo) at 16–256px, natively per
    size, into (a) `ui/resources/app-icon/usdcc-<size>.png`, compiled into `usdcc_ui` and exposed
    as `usdcc::ui::theme::appIcon()` — `theme::apply()` installs it as the window icon, so the
    title bar's logo (`TitleBar::updateLogo()`, now the icon rather than a plain accent square) and
    the running window's taskbar entry use it — and (b) `app/resources/usdcc.ico`
    (DIB frames below 256px, PNG at 256), embedded in the `.exe` through `usdcc.rc` for Explorer
    and pinned shortcuts. Verified by extracting the built `.exe`'s icon and by a window
    screenshot. The same script also emits the other platforms' formats: **macOS**
    `app/resources/usdcc.icns` (all eleven standard PNG-payload entries, 16px–1024px incl. the
    `@2x` types; `app/CMakeLists.txt` builds usdcc as a `MACOSX_BUNDLE` with it in
    `Contents/Resources` and `MACOSX_BUNDLE_ICON_FILE`) and **Linux** `app/resources/linux/`: a
    freedesktop `icons/hicolor` tree (8 PNG sizes 16–512px plus a scalable `usdcc.svg` with the
    colour placeholders filled in), and `usdcc.desktop` (`Icon=usdcc`), installed to
    `share/icons` / `share/applications` by `install()` rules (the project has no other
    install rules yet, so those cover only these files). `theme::apply()` also calls
    `QGuiApplication::setDesktopFileName("usdcc")` so Wayland shells can match the window to
    that launcher entry. Verified only what a Windows machine can: the `.icns` parses back
    structurally (header, lengths, every payload a PNG of the right size), the SVG renders
    identically to the raster in a browser, and a throwaway project running the exact CMake
    commands installs the expected Linux tree. **Not done / unverified:** actually building or
    running on macOS (the bundle conversion in particular — Qt plugin/library deployment for a
    bundle isn't set up) or Linux, and a runtime check of the Windows taskbar button.

27. **Added: a tool rail and a tool-options bar, in the main window's layout, that follow the active
    tool.** The design's left tool rail and options bar are two `QToolBar`s on the `QMainWindow`
    — the rail (Select/Move/Rotate/Scale icon buttons, `Qt::LeftToolBarArea`) down the left edge
    and the options bar (`Qt::TopToolBarArea`) full-width under the menu bar — **not** part of any
    viewport panel (the old per-viewport "Tool:" combo is gone). `ViewportToolBars`
    (`usdcc_usd_ui`: `viewport_tool_bars.*`, with `ToolRail` = a `QToolBar` of checkable actions and
    `ToolOptionsBar` = the widget hosted in the options toolbar; styles in `app.qss`; line-art
    glyphs, idle + white-on-accent "active" variants, generated by `tools/gen_theme_icons.py`) is
    created by `main.cpp` and owned by the window. **Shared tool state:** the tools and which is
    active live in a Qt-free `usdcc::tools::ToolSet` (`usdcc_tools`: `tool_set.*`) — one instance
    shared by every viewport, with two `usdcc::core::Signal`s (`activeToolChanged`,
    `optionsChanged`). The toolbars drive it; each `HydraViewportWindow` just draws with it
    (`setToolSet()`) and redraws when it changes, so there is no "current viewport" the toolbars
    must track, a viewport opened later (File > Open, Duplicate — which passes the same set) joins
    in automatically, and its `Signal::Connection`s drop out when it is destroyed. Sharing the
    `Tool` instances is safe: a tool only holds state for an in-progress drag, and there is only
    one mouse. Changes also flow the other way: if anything else calls `setActiveKind()`, the rail
    and options bar follow. **Options are described by the tools, not hard-coded in the UI:**
    `usdcc::tools::Tool` gained `options()` / `setOption()` with a Qt-free `ToolOption`
    (Choice / Toggle / Number, plus an `enabledBy` link) in `tool.h`; the bar builds a segmented
    control, checkbox or spin box per option and just reports changes back, so adding a tool
    option never touches UI code. Each tool keeps its own settings when you switch away and back.
    Options implemented — each backed by real behaviour, not placeholders: **Select** "Mode"
    New / Add / Subtract / Invert (a click on empty space only clears the selection in New mode;
    later replaced by Shift/Ctrl-click, item 47);
    **Move** "Space" Local / World (world axes for the gizmo and drag) plus **Snap** +
    **Increment** (scene units); **Rotate** Snap + Increment (degrees); **Scale** Snap + Increment
    (factor steps from the starting scale). Snapping is relative to the drag's start, which
    required Move and Rotate to measure the whole drag from its start instead of applying
    per-frame deltas (Scale already did); a snapped drag that hasn't reached its first increment
    authors no xformOp. **Not implemented:** the design's Lasso/Paint select shapes, Select
    Through, and Pivot (the design shows them; the tools have no such behaviour yet). Keyboard
    shortcuts for switching tools came later, as settings (item 40). **Draggable:** both bars can be dragged by a grip handle to
    another edge of the main window or floated (the options bar is limited to top/bottom, being a
    horizontal strip). `ViewportToolBars` watches each bar's move/resize and keeps an `area`
    property (left/right/top/bottom/floating) current so `app.qss` can draw the divider on the edge
    facing the content wherever the bar ends up; the rail turns horizontal when docked top/bottom.
    `MainWindow` now also saves/restores `QMainWindow::saveState()` (toolbar placement **and** the
    Log side panel's — previously not persisted; versioned, keyed by objectName) next to the ADS
    layout, and `buildViewMenu()` lists every toolbar's toggle action under View so a hidden one
    can always be brought back. **Verified:** a
    temporary headless C++ self-test (since removed) drove the tools with synthetic camera rays
    on an in-memory stage — all select modes, move/rotate/scale snapped and unsnapped, snapping
    relative to a non-zero start, world-space move on a rotated prim, no op authored on a bare
    press; a temporary in-process harness drove the real rail actions and option widgets,
    confirmed both toolbars sit in the left/top toolbar areas of the `QMainWindow`, and that
    external `ToolSet` changes update the rail and options bar; and real mouse input on the live
    window — select the cube, pick Move on the rail (the gizmo appears in the viewport), drag the
    X arrow (the cube moves, the gizmo follows); dragging the rail to the right edge and the options
    bar to the bottom; and a close-and-relaunch round trip that restores the rail on the right. Not
    exercised with the mouse: snapped drags, floating a toolbar, and two viewports at once.

28. **Fixed: the Debug build hit an access violation on every launch (usually swallowed,
    occasionally fatal), because the app and the Release-built OpenUSD disagreed on the C++
    runtime.** Symptom: Debug builds sometimes crashed at startup in `usd_sdf.dll`. Cause, found
    with a temporary vectored exception handler that wrote a symbolized stack: the faulting call
    is `HydraViewportWindow::updateEngineSelection()` → `UsdImagingGLEngine::SetSelected(
    m_selectedPaths)` → `SdfPath::GetPrefixes`. USD is built once, in Release (`/MD`,
    `_ITERATOR_DEBUG_LEVEL=0`), but a stock Debug usdcc used `/MDd` and `_ITERATOR_DEBUG_LEVEL=2`,
    where `std::vector` gains a debug-proxy pointer — so USD read our `std::vector<SdfPath>` with
    the wrong layout and iterated garbage "paths". Confirmed three ways: a compile-time check
    (Debug `std::vector` is not the 3-pointer layout; RelWithDebInfo's is), `dumpbin` (Debug
    `usdcc.exe` imports `MSVCP140D`/`ucrtbased`, `usd_sdf.dll` imports `MSVCP140`), and the rate:
    **20 of 20** Debug launches had that access violation. Most were harmless by luck (what the
    garbage points at varies), which is why it looked intermittent; RelWithDebInfo never showed it.
    The same mismatch also affects every other STL object crossing the boundary (return-by-value
    vectors, `std::string`) and makes the two sides free each other's memory on different heaps —
    the `SetSelected` call is just where it bit first, so fixing only that call would be
    whack-a-mole. **Fix (top-level `CMakeLists.txt`):** on MSVC every configuration now uses the
    release CRT (`CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL`) with `_ITERATOR_DEBUG_LEVEL=0`,
    **and the Debug configuration links the Release Qt and ADS builds** (`MAP_IMPORTED_CONFIG_DEBUG`
    on the `Qt6::*`/`ads::*` imported targets). The second part is essential: the first alone
    produced a heap-corruption crash (`0xC0000374`) on every launch, because Qt hands ownership of
    objects across its DLL boundary (`setLayout(new QHBoxLayout)` is deleted from inside Qt), so
    Qt, ADS, the app and USD must all share one CRT heap. vcpkg's deploy step copies from
    `debug/bin` for Debug and so would find nothing, so `src/cpp/app/CMakeLists.txt` runs the
    same `vcpkg z-applocal` step against the release `bin` for Debug, and the platform-plugin copy
    always uses `qwindows.dll`. **Result:** over 20 launches, 0 access violations and 0 deaths
    (was 20 and occasional); RelWithDebInfo unchanged; every target builds in both
    configurations and `usdcc.usd` imports. **Trade-off:** "Debug" now means unoptimised with full
    symbols, but without MSVC's debug-STL/heap checks, and it links the Release Qt (no Qt debug
    build to step into). **The principled alternative, not done:** build OpenUSD in Debug too and
    link it for the Debug configuration (a second `USD_INSTALL`), which restores the debug
    runtime everywhere at the cost of a full second USD build. Switch back to that if debug-STL
    checking or Qt debug builds are needed.

29. **Fixed: the Rotate tool went wrong as soon as a prim had been rotated about a second
    axis.** Reported as "fails at the third axis rotation". Each ring added the swept angle to
    one component of the prim's `rotateXYZ` value, but the rings are drawn on the prim's *own*
    axes, and Euler components only line up with those while the other two are zero. A
    headless drive of `RotateTool` (X, then Y, then Z drags, compared against the exact
    composition) was already off after the second drag: |R - expected| up to 0.67, and up to
    1.5 after two rounds in any order. **Fix (`rotate_tool.cpp`):** at press the prim's
    orientation is taken from the op's Euler value; each move rotates that start orientation
    about the grabbed object-space axis by the swept angle (snapped as a total, as before) and
    converts the result back to `rotateXYZ` degrees. The conversion is closed form for
    USD's `Rx * Ry * Rz` row-vector composition, handles gimbal lock (Y at +-90, Z kept where
    it was), and of the two equivalent triples plus whole turns picks the one nearest the
    previous value so the numbers don't jump mid-drag. **Verified** with a temporary headless
    harness (36 checks): single axes, X/Y/Z in all six orders twice around, no Euler jump above
    a few degrees per move, snapping, a rotated parent, a pre-existing compound Euler value,
    Y at 90 degrees, and sweeps past 180 and 300 degrees; 11 of the first 18 checks failed before
    the fix and all pass after. In the live app a ring drag spins the prim inside a ring that
    stays fixed on screen; the full three-ring sequence was not driven with the real mouse,
    because the window layout (and so the ring positions) differs between launches.

30. **Fixed: the Move tool's center handle was hard to grab.** The center box and the three
    axes all start at the same point, and the center was only chosen if strictly nearer than
    every axis, so a press a few pixels off the box picked an axis (a diagonal drag then
    moved the prim along one axis only). `MoveTool::pickHandle()` now returns the center
    whenever the press is within `kCenterPickNdc` (0.02, a bit more than the box's drawn
    radius) of the origin. Reproduced headlessly (presses 0.004 NDC off the origin grabbed X,
    Y or Z) and confirmed with a real mouse drag: the prim now follows the cursor in both
    axes. `ScaleTool::pickHandle()` had the same pattern and got the same fix afterwards
    (headless: presses 0.004-0.012 NDC off the origin grabbed a single axis, e.g. scale
    `(1, 25.9, 1)`, instead of scaling uniformly; now all five scale uniformly).

31. **Move/Rotate/Scale are `SelectTool`s.** `TransformGizmoTool` now derives from
    `SelectTool`, so prims can be picked while a transform tool is active. Its
    `mousePress()` (final) first calls the tool's `beginGizmoDrag()` (the old `mousePress()`
    body of each tool): a press on a gizmo handle starts the drag as before; any other press
    falls through to `SelectTool::mousePress()`, so the same Mode (New/Add/Subtract/Invert)
    applies. The options bar shows the gizmo's options first (Space, Snap, Increment), then
    Mode. Consequences: a press that misses the gizmo is now always handled, so left-drag on
    empty space no longer orbits with these tools (Alt+drag orbits, as for Select); with 0 or
    2+ prims selected every press is a selection click. Verified headlessly (Move/Scale
    handle-vs-select, Rotate ring-vs-select, Mode honoured; 75 checks, plus the 36 Rotate
    checks unchanged) and live (Move active, click cube then sphere: only the sphere is
    selected and carries the gizmo).

32. **File > Open Stage no longer blocks the UI.** `StageManager::openStage()` is now
    `adoptStage(loadUsdStage(id))`: `loadUsdStage()` (static, just `UsdStage::Open()`) is safe
    on a worker thread, `adoptStage()` registers the result on the UI thread. A new
    `StageOpener` (`usdcc_usd_ui`, Qt) runs the load on a `QThread::create` thread behind a
    window-modal `QProgressDialog` ("Opening x..."; busy bar, no Cancel or close button since
    `Open()` can't be interrupted). The dialog appears only after 300 ms so small stages
    don't flash it. After `adoptStage()` the label becomes "Preparing viewport..." and the
    dialog stays until the new viewport emits `HydraViewportWindow::firstFrameRendered()` (the
    first `Render()` is where Hydra builds its scene, and it needs the UI thread's GL
    context, so it can't be moved off it), with a 10 s safety timeout. If loading alone took
    over 100 ms that label is shown straight away; otherwise it is only visible if the dialog
    already was, because a blocked UI thread can't run the timer that would reveal it. A
    failed open shows a message box. The stage named on the command line still uses the
    blocking `openStage()` (no window yet, no dialog), and so does the Python binding. File >
    Open Stage is disabled while an open is in progress. Verified live with a 150k-prim, 26 MB
    stage (both phases visible, animated bar while loading), a small stage (no dialog), a
    garbage file (error box) and a command-line open.

33. **UI scaling.** `usdcc_ui` owns one `UiScaleController` (`scale_controller.h`), restored
    before widget creation by `theme::apply()`. Ctrl+Numpad+ and Ctrl+Numpad- change UI
    density in 10 percentage-point steps, clamped to 80–200%; View > UI Scale shows the current
    percentage and provides increase/decrease/reset actions. The application event filter
    reserves exactly Ctrl+Keypad plus/minus, so focused editors and floating panels work without
    consuming other shortcuts. `Appearance/uiScale` persists in the existing INI settings. Screen
    DPI remains Qt's responsibility. Stylesheets are regenerated from their original dimensions;
    resource URLs, colours and one-pixel hairlines are retained (the C++ section separator stays
    1px too). Explicit C++ widget/layout metrics use `scaled_metrics.h` bindings so existing and
    newly created controls follow the same scale without cumulative rounding; zero margins and
    spacings stay plain Qt calls, as they never change. Native viewport dimensions, camera state
    and scene/tool coordinates are unaffected.
    Tested by `scale_controller_test` in the `usdcc_ui_tests` executable (the shared test harness,
    run on Qt's offscreen platform): shortcuts — including a key press delivered through the
    window, which must count once — bounds, reset, persistence, late-created controls, custom size
    hints, title-bar sizing and drift-free theme reapplication (31 checks). Verified on Windows:
    RelWithDebInfo app/test builds and a live Ctrl+Numpad+ increase. Mixed-DPI monitor
    transitions and Linux/macOS have not been exercised.

34. **Stages menu.** File, Edit, View, **Stages**, Debug: one submenu per open stage (its short
    name, see `shortStageNames()`; the full identifier as tooltip), each offering a new panel of
    every registered `ViewPanel` type showing that stage, then "Close Stage..." (the same
    `closeStageInteractively()` as File > Close Stage, which stays). "No stages open" while there
    are none. Panel types live in `usdcc::ui::ViewPanelRegistry` (`view_panel_registry.h`):
    `main.cpp` registers Viewport, Outliner and Attributes with factories that capture what their
    constructors need, and `ViewPanelRegistry::open()` creates, names ("<type> - <stage file>",
    unique objectName) and docks a panel — tabbed next to an on-screen panel of the same class,
    else in the centre — then brings it to the front. The viewport created for a newly opened
    stage goes through it too. A new panel of a type always opens, even if one already shows that
    stage. Like the per-stage viewports before, these panels are not restored from a saved layout
    (their objectNames carry the session's stage cache id). `StagesMenu`
    (`usd/stages_menu.h`) rebuilds itself each time it opens. Tested: registry order, lookup,
    replacement and unique names (`view_panel_registry_test`); the menu, Outliner and the submenus
    for two stages checked in the app.

35. **Panel options menu.** Every `ViewPanel` toolbar starts with an options button (three
    horizontal lines, `theme/menu.png`) left of the stage dropdown; `addPanelControls()` adds
    both. Its menu is built each time it opens by the pure virtual `populateOptionsMenu()`, so
    `ViewPanel` is abstract (`duplicate()` is pure virtual too). Viewport: a Renderer submenu
    replaces the "Renderer:" dropdown (disabled until the viewport has been shown and its Hydra
    engine exists). Outliner: Expand to Selection, formerly a toolbar toggle. Attributes: Authored
    Only and Hidden Properties, formerly the Show button.

36. **Undo records changes instead of snapshotting the layer.** Every edit used to export
    the whole edit-target layer to text twice; on a 31 MB crate scene that froze the UI for
    about 4 s per edit (1.5 s per undo) and kept 258 MB per undo step. `UndoManager` now
    records each primitive change's inverse through an `SdfLayerStateDelegateBase`
    installed on the layer, so an edit, a drag, an undo or a redo costs under a
    millisecond there. See ATTRIBUTE_EDITOR.md §3.1 for how it works;
    `undo_structural_edits` checks exact round trips of creates, deletes, renames,
    reorders, metadata and time samples, and `undo_keeps_dirty_state` the dirty flag.

37. **Deploy folder (`tools/deploy.py`), toward M11.** Copies a build into a folder that
    runs without the dev environment: `bin\` (usdcc.exe, the app's, vcpkg's and OpenUSD's
    DLLs, Qt's platform plugin), `bin\usd\` and `plugin\usd\` (OpenUSD's plugins, in the
    places OpenUSD looks relative to `usd_plug.dll`), and `python\` (OpenUSD's Python's
    standard library, with usdcc, pxr, PySide6 and shiboken6 in `Lib\site-packages`).
    `PythonSettings::defaults()` uses `..\python` next to the executable when it has a
    standard library, instead of the build's absolute paths. Where the app and OpenUSD
    both ship a DLL (z.dll, libpng16.dll) the app's wins, as on the dev PATH. Checked by
    running the deploy with PATH cut down to Windows' own folders and no PXR_/PYTHON/QT_
    variables: Python, pxr, usdcc.ui and PySide6 import from the deploy, Storm renders,
    and every loaded DLL comes from the deploy or Windows. Still a script, not the
    planned CMake `deploy` target, and not yet tried on a clean machine.

38. **GL errors from the viewport.** Two sources of "GL error" floods in the log:
    - *On close* (`invalid operation` from HgiGL destructors, thousands): the native surface
      is destroyed before HydraViewportWindow, so the destructor couldn't make the context
      current and Hydra freed its GL objects without one. The engine is now released on
      `QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed`, while the surface still exists,
      and recreated with the same renderer if the window is shown again. Floating and
      docking a viewport keep its native window (no release); forcing the window to be
      destroyed and recreated (QWindow::destroy/create from a script) releases the engine
      cleanly and brings it back with the renderer that was picked (Embree).
    - *While rendering scenes with translucent geometry* (`invalid enum`, reported from
      HgiGLBuffer and HgiGL_ScopedStateHolder): HdxOitResolveTask asks the bound
      framebuffer about `GL_COLOR_ATTACHMENT0` to size its buffers, which is invalid on the
      window's default framebuffer. Storm now renders (and picks) into a
      QOpenGLFramebufferObject that is copied to the window each frame.
    Found with `USDCC_GL_DEBUG=1` (main.cpp): a debug context whose driver messages the
    viewport logs synchronously, with the stack of the failing call. The viewport also
    logs the GL version, profile and renderer it got.

39. **Collapsible side panels.** Double-clicking a docked `SidePanel`'s title bar, or its tab
    where side panels share a spot, collapses that panel and the panels tabbed with it to
    their title bars; doing it again expands them to the size they had (a floating panel's
    title bar still docks it on double-click, and floating a collapsed panel expands it).
    A panel collapses to its title bar's height, except one alone at the left or right
    edge, which collapses to a vertical title bar's width so the space goes to the
    viewports. The content is squeezed to zero rather than hidden, which would also shrink
    the panel's other side to the title's size. Mouse moves until the double-click's button
    is released are ignored: the title bar has just moved from under the cursor, and Qt took
    the next move for a drag, unplugging the panel and dropping it elsewhere at another
    size. `MainWindow` watches the tab bars
    QMainWindow creates and saves which panels are collapsed, with the size to expand to,
    under `MainWindow/collapsedSidePanels`. A collapsed Log counts errors as unseen, and
    its Show Log button expands it. Tested in `side_panel_collapse` (usdcc_ui_tests).

40. **Settings: one registry, a dialog, Python.** Preferences are typed, described
    settings in `usdcc::core::Settings` (Qt-free, in `usdcc_core` so the exe and the
    Python modules share one instance). `usdcc.ini` stores them through a QSettings
    backend. Edit > Settings… (`Ctrl+,`) builds a page per category from the definitions,
    so every page looks the same, and changes apply immediately. Python reads, writes and
    defines settings with `usdcc.settings`. The first settings:
    - the **accent color**, replacing every hard-coded `#3d8bfd`: `@accent` tokens in the
      stylesheets, `theme::accent()` in C++ painting;
    - the **UI scale**, moved onto the registry;
    - **tool shortcuts** Q/W/E/R on the tool rail. These are application-wide, so they
      work in the viewport's native window and in floating panels; text fields keep their
      letters.

    UI state (layout, panel filters, dialog sizes) stays as plain `appSettings()` keys. See
    [SETTINGS.md](done/SETTINGS.md).

41. **Toast notifications.** Stacked cards in a corner of the main window. The corner is a
    setting; toasts are timed or sticky; Info, Success, Warning and Error each have a color;
    a title and a multiline body set each toast's size.
    - Each toast is an owned frameless tool window, not a child widget, so it shows over the
      native GL viewport and not over other apps.
    - **Log flag:** `LogRecord::toast` marks a record (`USDCC_LOG_TOAST*`, or
      `usdcc.core.log(..., toast=)`). Such a record is kept at any level and reaches
      `ToastLogSink` from any thread. Warnings and errors get a Show Log button.
    - **Python:** `usdcc.toast`.
    - **Settings:** under Notifications.
    - **Library:** qt-toast was checked and not used. It places toasts on the screen, stays
      on top of every app and keeps global state. See [NOTIFICATIONS.md](done/NOTIFICATIONS.md).
    - **Not yet:** no existing message box has been converted.

42. **Faster builds.** A full RelWithDebInfo rebuild took 15.3 minutes on a 32-core
    machine, because it compiled one file at a time: no `/MP`, and MSBuild one project at a
    time.
    - **Parallel builds:** `/MP`, MSBuild's multi-tool task with one process limit shared
      across projects (`CMAKE_VS_GLOBALS`, so the Visual Studio IDE gets it too), and
      `--parallel` in `tools/build.py`. Full rebuild: 2.6 minutes.
    - **Precompiled headers:** MSVC's `/Bt+` then showed 88% (RelWithDebInfo) to 97% (Debug)
      of compile time in the front end, mostly the same OpenUSD and Qt headers again. So
      `cmake/pch/usd_pch.h` goes to `usdcc_usd` and `usdcc_tools`, and `ui_pch.h` (it plus
      Qt Widgets) to `usdcc_ui`, `usdcc_usd_ui` and the C++ test programs, through
      `usdcc_precompile_headers()`.
      - Ten typical files compile in 8.6 s instead of 41.1 s; most single files are 5–12×
        faster.
      - A full RelWithDebInfo rebuild takes 1.9 minutes.
      - The headers' own comments say what may go in them: stable third-party headers only,
        nothing that brings in `<windows.h>`.
      - The scripting targets (Python.h must come first) and the app have none.
      - `-DUSDCC_USE_PCH=OFF` builds without them, which checks that every file still
        includes what it uses.
    - **Copy race:** the parallel build exposed one. Targets sharing an output folder (the
      test programs, the Python modules) copied the same DLLs there at once, and one failed
      on the locked file. The copy steps now run one after another.

43. **V-Ray Render panel.** A Python plugin (`src/plugins/vray_render`) whose view panel
    renders its stage progressively with the V-Ray App SDK. See
    [VRAY_RENDER.md](done/VRAY_RENDER.md).
    - **Helper process:** V-Ray runs in a `python.exe` of its own. V-Ray's own OpenUSD has
      the same DLL names as usdcc's, and a crash there leaves usdcc running. Commands go in
      as JSON lines; events and RGBA images come back on stdout.
    - **Camera:** it follows the viewport camera live, or renders through a camera prim.
    - **Edits:** after one, the flattened stage is exported and loaded again.
    - **For it, and for any plugin:** `usdcc.app.active_viewport_camera()`, the events
      `viewport_camera_changed` and `stage_edited`, and `usdcc.settings.show()`.
      `HydraViewportWindow` has a public `frustum()` and a `cameraChanged()` signal;
      `ViewportViewPanel::activeViewport()` is the viewport last clicked in.
    - **Found along the way:**
      - V-Ray reads a USD file's prims only through its render settings.
      - Changes to the RenderViews V-Ray makes from the file are ignored while interactive
        rendering runs, so the helper drives a RenderView of its own.
      - The App SDK opens a frame buffer window of its own unless told not to.
    - **Not yet:** in-place updates instead of reloading after each edit, time, and the
      stage's own render settings.

44. **Shader connections in the Attribute Editor.** UsdShade connections can be made and
    broken where they used to only be shown. See [ATTRIBUTE_EDITOR.md](done/ATTRIBUTE_EDITOR.md)
    §4.3.
    - **Inputs:** a connect button at the far right of an input's row opens a dialog: the
      material's prims on the left, the picked node's attributes on the right, those that
      don't fit greyed with the reason. Once connected, the button disconnects, and the
      source is a link under the value, relative to the material, that selects it. The
      "connected" badge is gone.
    - **Shader outputs:** pills of the inputs they feed, each with an × that disconnects
      it, and a connect button whose dialog lists only unconnected inputs of the same type.
    - **The rules** (`shade_connections.h`, Qt-free): types match by value type, roles
      ignored. An input may also take an input of *any* Material or NodeGraph it is inside,
      where UsdShade's `CanConnect()` allows only the immediate one.
    - **Disconnecting** a connection a weaker layer makes authors an empty list in the edit
      target.
    - **Icons:** `link` and `unlink`, generated by `tools/gen_theme_icons.py`.

45. **Fit to View (F).** Frames the active viewport on the selected prims, or on the whole
    stage when nothing is selected. Also in the viewport's context menu, next to Reset Camera.
    - **What it frames** (`scene_bounds.h`, Qt-free): the world bounds the viewport draws,
      with the default and proxy purposes. Meshes are measured (`measuredBounds()`): the box
      round their points at the stage's time, posed by their skeleton, not the authored
      extent, which may be far too large and is at best a skinned mesh's rest pose. The rest
      comes from `UsdGeomBBoxCache`, as everything does past 50,000 prims or 10 million
      points, so that F doesn't wait on a huge stage. Invisible prims, and
      prims with no bounds (scopes, materials, cameras, lights), add nothing.
    - **Nothing to frame:** when every selected prim lacks bounds, or the stage has no
      geometry, a warning toast says so and the camera stays.
    - **The camera** keeps its direction and moves to the box's centre, back far enough that
      the box's bounding sphere fits both fields of view (`frameOrbitCamera()`).
    - **Clipping** now follows the orbit distance (`orbitClipping()`): 0.1 to 10000 at the
      default distance, both scaled further out, only the near plane closer in. Before, it
      was fixed at 0.1 to 10000, so a framed large or tiny scene would have been clipped.
    - **The key** is the `Shortcuts/viewport.fitToView` setting (F), on one
      application-wide action (`ViewportViewPanel::addFitToViewAction()`), as the tool keys are.

46. **Maximize a view panel.** Double-clicking a `ViewPanel`'s tab, or Maximize in its context
    menu, gives its dock area all the room; again (Restore Layout) puts the layout back. ADS has
    no such feature, and its `CDockWidget::showFullScreen()` only works on a floating panel.
    - **How** (`PanelMaximizer`, owned by `MainWindow`): at each splitter between the area and
      the dock manager, the children not leading to the area are hidden, and so are the side
      panels docked in the main window. Nothing is closed or moved, so viewports keep their
      renderers; restoring sets the splitter sizes and `QMainWindow` state saved beforehand.
      `saveState()`/`restoreState()` of the dock layout would have closed and reopened panels.
    - **Undocking by double-click** is replaced for docked panels; the context menu and dragging
      still undock, and a floating panel is left alone. A double-click on the empty part of the
      title bar still floats the area: it isn't a tab, and panels can't watch it as they move.
    - **Layout changes restore first**, so they don't happen out of sight: ADS showing a hidden
      part, the area closing, an area or panel added, a dock layout or side panel change.
    - **Never saved:** `MainWindow::closeEvent()` restores before saving the layout.
    - Tested in `panel_maximizer_test` (usdcc_ui_tests).

47. **Selection modifiers replace the Select "Mode" option.** The Select tool's New / Add /
    Subtract / Invert choice in the options bar is gone; the modifier keys held at the click
    pick instead: plain click replaces, **Shift+click** adds, **Ctrl+click** (Cmd on macOS)
    deselects, **Ctrl+Shift+click** toggles. A modified click on empty space leaves the
    selection alone. `HydraViewportWindow::mousePressEvent()` fills the new
    `ToolContext::shift`/`control`; Move/Rotate/Scale select the same way when a press misses
    the gizmo, and no longer list Mode after their own options. Tested in `move_tool_test` [13].

## 7. Milestones

Each milestone lists its goal, key deliverables, and exit criteria. Milestones are
mostly sequential but M6 (undo) and the cross-cutting workstreams in §8 run alongside
several of them rather than as a discrete phase.

### M0 — Repository & Build Bootstrap
- **Goal:** a clean checkout can configure, build, and produce an empty app window.
- Deliverables: repo layout per §3, `external/vcpkg` submodule, root `CMakeLists.txt`
  with `USD_INSTALL` parameter, vcpkg manifest with pinned Qt6/pybind11/OpenUSD deps,
  `readme.md` with build instructions, CI skeleton (configure+build on Windows & Linux;
  Windows first, see [CI.md](CI.md)).
- Exit criteria: fresh clone builds on both target OSes and launches an empty `QMainWindow`.

### M1 — Core Application Shell
- **Goal:** the docking framework and panel base classes exist and are exposed to Python.
- Deliverables: `QMainWindow` + Qt Advanced Docking System integration; `SidePanel` and
  `ViewPanel` base classes in C++ with Shiboken6 bindings; panel registration/layout
  persistence (save/restore docking state).
- Exit criteria: a trivial `ViewPanel` and `SidePanel` can each be created from both
  C++ and Python and docked/undocked interactively.

### M2 — OpenUSD Integration & Stage Management
- **Goal:** the app can load, hold, and enumerate multiple USD stages.
- Deliverables: `StageManager`/session concept (see §6.6); `pxr_boost::python` bindings
  wired into the embedded interpreter; stage open/close/reload; the "current stage"
  dropdown contract that all `ViewPanel`s will consume.
- Exit criteria: multiple stages can be opened simultaneously and enumerated from both
  C++ and Python.

### M3 — Hydra Viewport
- **Goal:** `ViewportViewPanel` renders a stage and lets the user navigate it.
- Deliverables: Hydra render index wired to the panel, render-delegate enumeration and
  switching, camera navigation (orbit/pan/zoom), per-panel stage selection.
- Exit criteria: any loaded stage can be viewed and navigated in at least two different
  render delegates.

### M4 — Scene Introspection Panels
- **Goal:** users can see and edit stage structure and prim attributes.
- Deliverables: `OutlinerViewPanel` (tree view: rename/disable/select/reorder prims);
  `AttributesViewPanel` (view/edit all USD attribute types for the selected prim);
  selection state shared across panels for the active stage.
- Exit criteria: a prim renamed/reordered in the outliner and an attribute edited in
  the attributes panel are both reflected live in the viewport.

### M5 — Editing Tools & Gizmos
- **Goal:** viewport-driven transform editing.
- Deliverables: `SelectTool` (click-to-select), `MoveTool`, `RotateTool`, `ScaleTool`
  with standard 3D gizmos; tool switching UI.
- Exit criteria: selected prims can be translated/rotated/scaled via gizmo manipulation
  and the resulting USD transform ops are correct.

### M6 — Undo/Redo Framework *(cross-cutting; starts alongside M2, hardens through M5)*
- **Goal:** every mutation path (UI, scripting, plugins) is undoable.
- Deliverables: command layer bridging USD change notices to `QUndoStack`; per-
  stage/session undo stacks (pending §5 item 6); undo coverage for stage edits from
  the outliner, attributes panel, gizmo tools, and the USDA panel's "apply" action.
- Exit criteria: every edit surface introduced by M2–M5 is undoable/redoable without
  corrupting stage state.

### M7 — Scripting & Python Extensibility
- **Goal:** users can script the running application.
- Deliverables: `ScriptEditorSidePanel` (editor, syntax highlighting, load/save, run);
  embedded interpreter exposing `usdcc.core`/`usdcc.ui`/`usdcc.usd`/`usdcc.tools`;
  pybind11 bindings for the non-UI, non-USD C++ classes; error surfacing into logging
  (§6.7) instead of crashing the app.
- Exit criteria: a script run from the panel can open a stage, edit a prim, and drive
  the undo stack identically to a UI-driven edit.
- Planned in [SCRIPTING.md](done/SCRIPTING.md): one embedded Python (the one OpenUSD was built
  with), the app's live objects as embedded modules, one undo step per Run, the Scripting
  panel, startup scripts, and Python-made UI once PySide is built.
- Follow-up, planned in [VSCODE.md](done/VSCODE.md): running, completing and debugging scripts and
  plugins from VS Code, through a local pipe into the app, type stubs, `debugpy` and an extension.

### M8 — Layer Editing & Logging
- **Goal:** low-level layer inspection/editing and centralized diagnostics.
- Deliverables: `USDASidePanel` (USDA text view/edit with explicit apply);
  `LogPanel` (filter/search) backed by the shared logging framework (§6 item 7).
  The logging half is planned in [LOGGING.md](done/LOGGING.md): one hub fed by usdcc C++,
  Qt, OpenUSD (`TfDiagnosticMgr` delegate), Python and native stdout/stderr, plus a
  log file on disk.
- Exit criteria: a manual USDA edit applied through the panel round-trips correctly
  and is undoable; log messages from C++, Python, and plugins all appear in one place.

### M9 — Plugin System
- **Goal:** third parties can extend the app in C++ or Python without forking it.
- Deliverables: plugin manifest schema, discovery/loading mechanism, lifecycle hooks
  (load/unload, register panels/tools), versioning/compatibility policy, a minimal
  example plugin in each language, `docs/PLUGIN_SDK.md`.
- Exit criteria: the example C++ plugin and example Python plugin each register a
  panel and a tool that behave identically to built-in ones.

### M10 — Dialogs & Settings
- **Goal:** persistent app configuration and license/extension transparency.
- Deliverables: Settings dialog (persisted app settings); Info dialog listing
  third-party libraries with version/license and all registered USD extensions
  (feeds off the plugin registry from M9).
- Exit criteria: settings persist across restarts; Info dialog accurately reflects
  installed third-party components and currently registered extensions.

### M11 — Packaging & Deployment
- **Goal:** a one-command deployable build.
- Deliverables: `deploy` CMake target producing a launchable package folder,
  including required OpenUSD build-tree files; per-OS packaging (installer or
  archive); CI artifact publishing; the from-source PySide6/Shiboken6 build
  (§6 item 11) folded into this rather than a manual local step.
- Exit criteria: the deploy output runs standalone on a clean machine (no dev
  environment) on each target OS.

### M12 — Hardening & Release Readiness
- **Goal:** production-quality baseline.
- Deliverables: test coverage across the workstreams in §8, performance pass against
  the target scale (§6.8), crash/error isolation for plugins and scripts (§6.9),
  `docs/ARCHITECTURE.md`, changelog populated, license/compliance finalized (§5 item 3).
- Exit criteria: defined performance targets met; no known crash-on-plugin-error paths;
  documentation set complete.

### M13 — Attribute Editor Revamp
- **Goal:** a categorized property editor with a typed editor for every USD value type,
  a transform-stack editor, and Move/Rotate/Scale that can target one specific xformOp.
- Deliverables: see [ATTRIBUTE_EDITOR.md](done/ATTRIBUTE_EDITOR.md). Undo edit sessions
  (which also make gizmo drags undoable) and live panel refresh; widget kit plus
  Debug > USD Data Types gallery; rewritten `AttributesViewPanel` with schema-derived
  categories; transform stack add/remove/reorder; per-op tool targeting.
- Exit criteria: every `SdfSchema::GetAllTypes()` type has an editor or a counted
  fallback; the panel updates live during gizmo drags; every panel, stack and gizmo
  edit is a single undo step; with two scale ops, the Scale tool edits only the
  targeted one.

### M14 — Blender Mesh Tools
- **Goal:** native mesh editing through a C++ plugin built with every app, using Blender BMesh,
  with OpenUSD remaining the authoritative scene and undo representation.
- Deliverables: [BLENDER_MESH_TOOLS.md](done/BLENDER_MESH_TOOLS.md), a pinned private Blender
  backend, USD geometry/attribute conversion, asynchronous jobs, and whole-mesh
  triangulate, merge by distance, limited dissolve, normals, decimate, and bevel commands.
- Licensing: our original source remains BSD-3-Clause; the linked Blender configuration
  has a separate GPL-compliant distribution and complete dependency/source review.
- Exit criteria: the build feasibility gate passes; supported geometry, UVs, and
  material assignments survive operations; each invocation is one undo step; stale
  and failed jobs leave the stage unchanged; Windows and Linux packages satisfy
  the operation, lifecycle, and licensing checks in the feature plan.

## 8. Cross-Cutting Workstreams

These run throughout, not as discrete milestones:

- **Testing:** GoogleTest (C++), `pytest` (Python bindings), headless stage-load smoke
  test in CI, gizmo/undo regression tests as M5/M6 land.
- **CI/CD:** build matrix per §6.2, vcpkg dependency caching, deploy-artifact publishing
  once M11 exists.
- **Documentation:** `docs/changelog.md` kept current per change; `docs/ARCHITECTURE.md`
  and `docs/PLUGIN_SDK.md` added once M1/M9 stabilize.
- **Coding standards:** `.clang-format`/`.clang-tidy`, Python style (PEP 8 + the
  `usdcc.*` mirroring convention), error-handling convention at the C++/Python boundary.

## 9. Status

| Milestone | Status |
|-----------|--------|
| M0 Repository & Build Bootstrap | Done for Windows and Linux — vcpkg submodule, root CMakeLists.txt, `FindUSD.cmake`; Windows and Linux (Ubuntu 24.04, GCC 13, [LINUX_WSL.md](LINUX_WSL.md)) build and pass the tests, locally and in CI ([CI.md](CI.md): `build.yml` has a `windows` and a `linux` job, with the OpenUSD and PySide6 assets). Done since: PySide6 on Linux ([ARM64_RELEASES.md](done/ARM64_RELEASES.md) §2) and macOS ([MACOS.md](MACOS.md), [CI.md](CI.md) §9). USD is now a hard `find_package(USD REQUIRED)` dependency of the whole app (§6 item 22 — `usdcc::ui::ViewPanel` unconditionally needs `usdcc::usd::Stage`/`StageManager`), retiring the "app shell builds standalone before M2" property this milestone originally established |
| M1 Core Application Shell | Done — Qt Advanced Docking System integrated into `MainWindow`, `SidePanel`/`ViewPanel` C++ base classes with the real panels built on them, dock layout persists across restart (verified). From Python (both need PySide6 built against vcpkg's Qt, `tools/build_pyside.py`; see §5 item 10 and §6 item 11): a `usdcc.ui.SidePanel` subclass (Shiboken6-bound) docks with `usdcc.app.add_side_panel()` and keeps its place in the saved layout (M7 phase 5); a `usdcc.ui.ViewPanel` subclass registers with `usdcc.app.register_view_panel()` and runs inside a C++ `ScriptedViewPanel` (options button, Stage dropdown, Stages menu, docking, floating and Duplicate like the built-in panels). `ViewPanel` itself stays unbound (§6 item 22): see [SCRIPTING.md](done/SCRIPTING.md) §8 for why Python view panels are hosted instead |
| M2 OpenUSD Integration & Stage Management | Exit criteria met and verified — `usdcc::usd::StageManager` (open/close/enumerate/current-stage tracking) works from both C++ (Qt signals; standalone smoke test) and Python (`usdcc.usd` pybind11 module; standalone smoke test). Python side deliberately never passes a `UsdStageRefPtr`/`Usd.Stage` across the pybind11⇄pxr_boost::python boundary — that was tried via a custom pybind11 type_caster and confirmed to corrupt unrelated boost::python state — instead every opened stage is registered in `UsdUtilsStageCache::Get()` and only its plain-integer cache id crosses into Python, which retrieves the real stage via USD's own bindings (see §5 item 11). Remaining for a later pass: `ViewPanel`'s actual stage-dropdown UI (needs a real `ViewPanel` subclass to hang it on, M3/M4) and exposing `StageManager`'s Qt signals to Python |
| M3 Hydra Viewport | Exit criteria met and verified — `ViewportViewPanel`/`HydraViewportWindow` (`usdcc_usd_ui` target, renamed from `usdcc_usd_viewport` in M4 — see §6 item 14) render a stage correctly (confirmed by the user directly: red cube and blue sphere, correctly shaded/lit) in both `HdStormRendererPlugin` and `HdEmbreeRendererPlugin`, with working orbit/pan/zoom camera navigation, per-panel stage selection, render-delegate switching, `MainWindow` File > Open Stage, and a `usdcc.exe <stage-path>` / `tools/run.py --scene <path>` CLI path. Two real bugs were found and fixed along the way (see §6 item 12): geometric pixel corruption (fixed by moving from `QOpenGLWidget` to a `QWindow`-based `HydraViewportWindow`) and all-black shading (fixed by explicitly clearing color+depth before each `Render()` call, since `HgiInteropOpenGL`'s compositing step assumes the caller already did). A cosmetic `HgiInteropOpenGL`/`HgiGLTexture` GL-error log spam remains unexplained but doesn't affect the visible output. Remaining for a later pass: `OutlinerViewPanel`/`AttributesViewPanel` (M4) |
| M4 Scene Introspection Panels | Exit criteria met and verified — `OutlinerViewPanel` (rename/disable/select/reorder via a custom `UsdPrimTreeModel`) and `AttributesViewPanel` (view/edit via `TfType`-based dispatch) are docked alongside the viewport; selection is shared per-stage through `StageManager` (see §6 item 14 for the full design). Verified end to end through the real, wired-up UI code paths (tree/table widgets, model roles, the outliner's context menu): select, rename, selection-follows-rename, disable, attribute edit, and reorder all confirmed correct against direct stage introspection; the disable case was additionally confirmed *visually* — a screenshot taken after deactivating a prim via the outliner's checkbox showed it correctly absent from the live Hydra render, satisfying the "reflected live in the viewport" exit criterion. The Attributes panel has since been rewritten under M13 (every value type editable, schema-derived sections) |
| M5 Editing Tools & Gizmos | Exit criteria met and verified — `SelectTool` (GPU-picking click-to-select via `UsdImagingGLEngine::TestIntersection`), `MoveTool` (axis/plane/free-constrained translate), `RotateTool` (axis-ring rotate), and `ScaleTool` (axis/uniform scale) all live in the new `usdcc_tools` target and are wired into `HydraViewportWindow`/`ViewportViewPanel`'s new "Tool:" combo (see §6 item 15 for the design). Verified through the real, wired-up code paths — synthetic mouse-drag events sent to the actual `HydraViewportWindow` for Move/Rotate, a hand-built `ToolContext` calling `ScaleTool` directly for Scale — confirming the resulting `xformOp:translate`/`rotateXYZ`/`scale` values, plus a screenshot showing the gizmo rendering correctly (no black-viewport or corruption regression) on the moved/rotated/scaled prim. One real bug was found and fixed along the way: the verification harness itself crashed inside ADS (`qtadvanceddocking-qt6.dll`, access violation) from calling `setCurrentDockWidget()` on a `CDockAreaWidget*` captured *before* `MainWindow::restoreLayout()`, which can rebuild dock areas from a saved layout and leave that earlier pointer dangling — fixed by fetching the dock area live via `CDockWidget::dockAreaWidget()` at the point of use instead of caching it. Known gaps: multi-selection gizmo editing is unsupported (no gizmo drawn), and `RotateTool`'s object-space rings (see §6 item 17) are only exact for a single-axis rotation |
| M6 Undo/Redo Framework | In progress — a per-stage Qt undo manager records the changes to the current edit-target layer (§6 item 36) for attribute edits, outliner sibling reordering and (as of M13 phase 1) gizmo drags, which use edit sessions so a whole drag is one step; Edit > Undo/Redo is wired, and the viewport now redraws on every stage change so undo/redo shows immediately. Script runs are one undo step per stage they change (M7 phase 2). Rename, activate, delete and reparent are undo steps too (`prim_actions`; [PRIM_DELETE.md](done/PRIM_DELETE.md), [OUTLINER_REPARENT.md](done/OUTLINER_REPARENT.md)), as are the Layer Editor's, Variant Editor's and Material Editor's edits. Not yet checked against the exit criterion surface by surface |
| M7 Scripting & Python Extensibility | Done — planned in [SCRIPTING.md](done/SCRIPTING.md) (five phases, all done). Phase 1 done: one Python (OpenUSD's) in the build, `usd.pyd` rebuilt for it, the embedded interpreter (`PythonRuntime`) with Python's output in the log, Debug > Run Python File. Phase 2 done: scripts work on the app's stages, selection, undo history and tools (`usdcc.usd`/`app`/`core`/`tools`); one script run is one undo step per stage it changed; the exit criterion is tested. Phase 3 done: the Script Editor panel (editor with highlighting, Run / Run Selection, output pane, files). Phase 4 done: startup scripts in `%LOCALAPPDATA%/usdcc/scripts/startup`, `--script`, `--no-startup-scripts`. Phase 5 done: PySide6 built for OpenUSD's Python (`tools/build_pyside.py` fixed), `usdcc.app.main_window()` and `add_side_panel()` for Python-made side panels that keep their place in the saved layout |
| M8 Layer Editing & Logging | Done — the layer half is [LAYER_EDITOR.md](done/LAYER_EDITOR.md) (all four phases) and the USDA panel [USDA_VIEW.md](in-progress/USDA_VIEW.md) (phases 1 to 3, editing included; a very big layer that must be exported still blocks, which [PANEL_BUSY.md](done/PANEL_BUSY.md) phase 3 plans to fix). The logging half is done: planned in [LOGGING.md](done/LOGGING.md), all five phases (phase 5, Python's output in the log, was built with M7 phase 1). Phase 1 done: `usdcc_core` is now a shared library holding the `LogHub`, `USDCC_LOG_*` macros, a rotating log file in `%LOCALAPPDATA%/usdcc/logs`, first log calls in stage/viewport/undo/layout code. Phase 2 done: OpenUSD diagnostics (`TfDiagnosticBridge`) and Qt messages (`QtMessageBridge`) reach the log, a console sink for Debug builds, and the open-stage failure dialog names the error. Phase 3 done: the `LogPanel` replaces the stand-in (filters, search, details, follow mode, unseen-error title, Show Log from the failure dialog, Debug > Emit Test Log Messages). Phase 4 done: native stdout/stderr (TF_DEBUG, printf from libraries) is captured into the log |
| M9 Plugin System | Done — [PLUGINS.md](done/PLUGINS.md) (all six phases), C++ plugins in [PLUGIN_SDK.md](PLUGIN_SDK.md) with `src/plugins/cpp_example`, shared Python packages ([PYTHON_PACKAGES.md](done/PYTHON_PACKAGES.md)), developing plugins in the app ([PLUGIN_DEV.md](done/PLUGIN_DEV.md)) |
| M10 Dialogs & Settings | Mostly done — the settings registry, `usdcc.settings`, and the Settings dialog with Appearance, Shortcuts, Viewport, Python, Renderers and USD pages ([SETTINGS.md](done/SETTINGS.md)); toast notifications (§6 item 41). The Info dialog is two: Help > About usdcc (version, commit, components) and Help > USD Runtime (every USD plugin, file format and render delegate, [USD_RUNTIME.md](done/USD_RUNTIME.md)). Still open: third-party licences are files in the deploy (`licenses/`), not listed in the app |
| M11 Packaging & Deployment | Mostly done — `tools/deploy.py`, and `release.yml` builds a Windows 7z and a Linux tar.xz for each GitHub release, with PySide6 from its CI asset ([RELEASE.md](RELEASE.md)); in-app updates ([UPDATES.md](done/UPDATES.md)). macOS and the update packages are in the releases since 26.12.1 ([MACOS.md](MACOS.md), [UPDATES.md](done/UPDATES.md) §5 and §9). Still open: signing ([UPDATES.md](done/UPDATES.md) §8) |
| M12 Hardening & Release Readiness | Started — [CHANGELOG.md](../CHANGELOG.md) is kept per release, a plugin's Python errors are logged rather than fatal, and one that crashed in `activate()` is turned off at the next start ([PLUGINS.md](done/PLUGINS.md) §3.6). Still open: `docs/ARCHITECTURE.md`, a performance pass against §6.8, a test-coverage review |
| M13 Attribute Editor Revamp | Done (all five phases) — undo edit sessions and undoable gizmo drags, `Stage::changed` live refresh, `ValueTypeInfo`, the `usdcc_tests` CTest target, the property widget kit and Debug > USD Data Types (112 types, all with an editor), the categorized `AttributesViewPanel`, the transform-stack editor (add/remove/reorder/rename/pivot/bake/convert), and Move/Rotate/Scale targeting one specific xformOp (all six Euler orders, single-axis rotates, orient, and `transform` matrix ops). See [ATTRIBUTE_EDITOR.md](done/ATTRIBUTE_EDITOR.md) §12; §9 there lists what's still out of scope |
| M14 Blender Mesh Tools | Editing/distribution tooling implemented; plugin always built/enabled. Six native commands, conversion, jobs, cancellation/stale checks and undo/rollback. Windows and Ubuntu/WSL builds/tests pass. Artifact-specific [Windows](BLENDER_DISTRIBUTION_REVIEW.md) and [Linux](BLENDER_LINUX_DISTRIBUTION_REVIEW.md) license/source reviews, accompanying sources and file-integrity gates are complete. Linux includes exact Ubuntu Python patches and distro source receipts. No binary publication. See [BLENDER_MESH_TOOLS.md](done/BLENDER_MESH_TOOLS.md) sections 14–15 |
