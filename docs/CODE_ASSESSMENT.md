# Code assessment

A review of usdcc's own C++ (about 170k lines in `src/cpp` and `src/plugins`, not the
tests or `external/`) for three things: whether the same job is done the same way
everywhere, whether the code avoids the common C++ and Qt pitfalls, and where it spends
time it doesn't need to. December 2026, at commit `d04f74d`; line numbers are from that
commit and will drift.

How it was done: six reviews by area (viewport and rendering; stage, data model and
editing; editors, panels and dialogs; core, ui and app; scripting, peers, assets and
node; plugins and the build), each reading the code, plus whole-tree greps for the
counts. Nothing was built or run, so no defect below is reproduced. Each finding says
how sure it is:

- **Checked**: read again after the review, the whole code path. The mechanism is
  certain; whether a user can reach it is said where it isn't obvious.
- **Reported**: found by one of the reviews by reading, not read again.

[STABILITY.md](in-progress/STABILITY.md) is the plan this adds to. Two facts from it change how
severe a defect is: `Application::notify` (`src/cpp/app/src/main.cpp:184`, STABILITY.md
§2.3) catches an exception that leaves an event handler or a slot, so in the UI an
exception leaves work half done and shows a toast rather than ending the app; and an
exception that leaves a worker thread still ends it.

## Where things stand

*Updated 2026-12-03, after the pull requests below merged.* The rest of this document is
the review as it was, at `d04f74d`; this section says what has been done about it since.
"Open" means nobody has worked on it yet, not that it was looked at and kept; "in
progress" means a pull request for it is being prepared.

| Finding | State |
|---|---|
| §3 defects 1–10, and three of 11 | Fixed in #183. Item 4's other three limits (connections still joining, state maps, transfer offers) in #199. Item 5 (S3 over plain http) is fixed by removing the fallback: plain http only for a server configured with an `http://` URL |
| §3 item 6, worker threads | `core::guarded()` in #183; then one way to run work off the UI thread, `core::runOnWorker()` with `core::Latest`, in #192, which also replaced the per-site generation counters. The two nested event loops behind modal progress windows became non-modal with Cancel (#192), and session loading followed (#196). The viewport broadcast encoder moved onto it in #197 |
| §3 item 11, the rest | Fixed in #217, each with a test but `makeCurrent()` (no GL in the tests that could reach it) and Vulkan: a viewport's selection outline and collider overlay let go of a stage it no longer shows, and the asset-environment toast holds its stage weakly (the app smoke test, under Xvfb on Linux CI); `duplicate()`'s camera applied once; `makeCurrent()` checked before every Hydra call; `PackInstaller` stops and joins its copy thread before removing the folder it writes to; Jolt's update errors reported; the plugin SDK's `Host` has a version and a size the app checks before calling a plugin (PLUGIN_SDK.md §3). Vulkan gives an acquired image back after a throw and checks the results it ignored, but isn't built in CI: it waits for a check on Windows with an NVIDIA GPU. Not part of it: the unsynchronised cross-thread state, of which the FBX package resolver's pointer into its cache, read after the lock is released, is still there |
| §3, language use | `[[nodiscard]]` on `Signal::connect`, its `Connection` and `whileStageLives()` in #217; nothing in the code dropped one. Open: assertions and thread checks, rule-of-five on the owning plugin structs, zeroing key material |
| §2.4 shared pieces 1–3 | Done: text, path and size helpers in `core/qt_text.h` (#190); `ViewPanel::scheduleRefresh()` on `ui::DeferredRefresh`, with panels waiting while hidden (#191); `core::runOnWorker()` (#192) |
| §2.4 items 4–6 | Open: a scope-guard helper, grep rules for logging, settings and the data folder in CI, shared resolver code |
| §4 items 1–8 | Fixed: Outliner (#184), viewport frames, gate, stage camera and selection outline (#186), Property Sheet (#193), batch edits in one change block (#188, found broken on MSVC by its own test before it merged), Dope Sheet and Curve Editor (#189), hidden panels (#191; the primvar tracker in item 8 is still open) |
| §4 item 15 | Partly, in #186: colour-view parameters, grid lines and the UI scale are kept between frames. The HUD's full-window upload and the physics overlay's re-parse are open |
| §4 items 9–11 | Fixed, with the gain measured by a test in each. Remote assets (#202): listings shared as `shared_ptr<const Listing>` and fetched once for all threads, `defaultConfig()` shared instead of copied, one search per resolved path; 4000 files of one folder went from 2.5–3.0 s to 128 ms. Peers transfers (#204): a receiving transfer writes, hashes and checks its files on a thread of its own, with `ack` once a piece is on disk; resuming 1280 MB held the room's thread for 2754 ms, now 14 ms. RTX (#206): the snapshot is flattened on the UI thread and written out on a worker (65 ms → 16 ms on the UI thread for 1000 meshes); lights' numeric inputs update in place; with a selection, one render a frame. Still open: `Endpoint::cacheId()` hashing per call; on the sender's side, the scene bundles (written with `writeSceneBundle()` on the GUI thread, then hashed), Python's `peers` module and the shared-image and shared-stage snapshot files still hash synchronously; #206's engine part (in-place light writes, the clean copy only when converged) is not built in CI and waits for a check on a machine with an NVIDIA GPU |
| §4 items 12–14, 16–20 | Open. The measured baseline of the whole app on large stages is [PERFORMANCE_BASELINE.md](PERFORMANCE_BASELINE.md): its §5 ranks what to fix by what it costs, and says which of these aren't worth doing now |
| §5, structure | `main()` is done: split into an `AppContext` and setup files, with the teardown order fixed. The other large units are open |
| §6, warnings and clang-tidy | Done: a warning set with third-party headers as `SYSTEM` (#185, #195), CI failing on any warning on all five platforms and on any clang-tidy finding, and more clang-tidy checks (#198). #198's warnings also found a real crash: under C++20, OpenUSD's `TfRefPtr<T> == TfWeakPtr<T>` resolves to an operator that calls itself |
| §6, clang-format | Done (#234): a `.clang-format` matching the code as it was, one reformat of about 1% of lines (in `.git-blame-ignore-revs`), and CI checking a pull request's C++ files with clang-format 22.1.8. Later: include sorting, constant and plain-enum naming, a column limit |
| §6, the rest | Open: clazy, compile time, layering, symbol visibility |

## 1. Summary

The basics are already modern and unusually uniform: `m_` members everywhere, no
`NULL`, no `SIGNAL()`/`SLOT()`, no `using namespace` in a header, `#pragma once`
throughout, `std::optional` (865 uses), `enum class`, `override` (960), RAII signal
connections, a context object on almost every `connect`, `error_code` overloads of
`std::filesystem` almost everywhere, and one undo pattern for every stage edit.

What is missing:

- **Enforcement.** No compiler warnings and no clang-format (§6). Nothing stops the
  patterns below from spreading. (clang-tidy has since been added: see §6.)
- **Shared helpers.** The same small helpers are written again file by file: `qs()`
  47 times, path conversion 20 times with three different behaviours (§2.3).
- **A dozen real defects** (§3), among them a use-after-free at exit, undo that can stop
  recording, a busy loop, and peer and server input that is trusted.
- **Work that scales with the stage on every change** (§4): the Outliner, the Property
  Sheet, the Dope Sheet and panels that are hidden. On a stage of 100k prims these, not
  rendering, are what make the UI slow.

## 2. Coherence

### 2.1 Already uniform (keep as the standard)

- Logging through `USDCC_LOG_*` with a dotted category, the level checked before
  formatting (354 sites).
- `core::Signal` for classes that aren't QObjects, Qt signals for those that are. Every
  `Connection` is held as an RAII member; no dropped connection was found.
- 815 `connect` calls with a context object, 4 without; no `QTimer::singleShot` or
  queued `invokeMethod` without one.
- One way to change the stage: `UndoManager::apply` / `beginEdit` … `endEdit`, recorded
  as inverse ops by the layer's state delegate. Every `*_actions.cpp` follows it.
- One way to hear about changes: `Stage::changed(StageChanges)`
  (`src/cpp/usd/src/stage.cpp:74-113`); no panel registers a `TfNotice` itself.
- Modal dialogs only collect input; the edit is then made by path through the undoable
  actions, so no `UsdPrim` or layer handle is held across `exec()`.
- `usdcc_usd` is free of Qt, as `docs/PLAN.md` says it should be.

### 2.2 The same job, done several ways

| Job | Majority | Others |
|---|---|---|
| Logging | `USDCC_LOG_*` (354) | peers: `qCInfo`/`qCWarning` only (39, worst `peers/src/room.cpp`); assets: `TF_WARN`/`TF_RUNTIME_ERROR` (16); plugins: also `fprintf(stderr)` (`rtx_render_native/vulkan_window.cpp:821`). peers and assets don't link `usdcc_core`, so this is structural. `usdcc.peers` arrives under two sources (`qt` and `usdcc`) |
| Error return | `bool` + `QString* error` (96 in headers) | `std::string* error` (41); "empty string means OK" (`movePrims`, `deletePrims`); `assets::Result<T>`; result structs (`PrimvarEdit`, `ScriptRunner::Result`); a few throws (`asset_sources.cpp:69-76`, `render/hydra_final_renderer.cpp:154`) |
| OpenUSD namespace | `PXR_NS::` (271 files) | `PXR_NAMESPACE_USING_DIRECTIVE` (66 files); `using namespace PXR_NS` (30) |
| Worker thread | `QThreadPool` + `QPointer` + generation + `invokeMethod(qApp, …, Queued)` | detached `std::thread` (`usda_view.cpp:844`, `asset_picker.cpp:819`, `mesh_import_actions.cpp:544,589`, `assets/src/no_wait.cpp:103`, `app/app_updates.cpp:337,605`); `QThread::create` + nested `QEventLoop` (`asset_servers_editor.cpp:193`, `asset_environment.cpp:172`, `scripting/src/session_controller.cpp:54`); `QThread::create` + `finished` (`schema_library_editor.cpp:744`) |
| Refreshing a panel after a change | — | Seven hand-written debounces: 100 ms with no check for hidden (`layer_editor_view_panel.cpp:305`, `dependencies_view_panel.cpp:107`), 150 ms skipped while hidden (`schema_explorer_view_panel.cpp:302`), 500 ms (`usda_view.cpp:447`), 30 ms (`variant_editor_dialog.cpp:285`), 50 ms (`material_editor_view_panel.cpp:271`), `singleShot(0)` + flag (`usd_shade_graph_model.cpp:169`) |
| Settings | `core::Settings` (159 sites, 120 definitions) | `ui::appSettings()`, raw `QSettings` on the same INI (84 calls in 38 files), sharing groups with no collision check: `FinalRender/*` (`app/main.cpp:1539-1551` vs `1597-1619`), `Peers/*`. Two files make their own `QSettings` (`ui/src/log_panel.cpp:124`, `scripting/src/script_editor_side_panel.cpp:216`) |
| The user's data folder | `ui::userDataFolder()` | `QStandardPaths::writableLocation` directly, 8 sites (§3, item 7) |
| Environment variables | — | 84 `getenv`-family sites in 35 files, 29 `USDCC_*` names, no list |
| Catching a Python exception | `catch (std::exception&)` + `logPythonError` (about 36) | `error_already_set` only: `python_runtime.cpp:365,375,410,579`, `plugin_manager.cpp:932,1140`; two catches: `scripted_tool.cpp:95-162`, `peers_module.cpp:505` |
| Observers | `core::Signal` | `ShaderNodeCatalog::subscribe(int id)` (`shader_node_catalog.cpp:543-557`) |
| Singletons | function-local static | `qApp->findChild` (`ui/src/scale_controller.cpp:41-46`); static pointer + `setInstance` (`RenderNetwork`, `RenderQueueClient`, `SharedStages`); about 17 static `std::function` hooks set in `main()` capturing its locals, two cleared at exit (`app/main.cpp:2018-2019`) |
| Secrets at rest | `assets::CredentialStore` (Keychain, Secret Service, Windows Credential Manager) | peers: its own Win32 copy (`peers/src/identity.cpp:41-67`) and a 0600 file on macOS and Linux (`:120-140`) |
| Constant-time compare | — | hand-written twice (`peers/src/room.cpp:51`, `node/queue_web.cpp:50`) while libsodium's `sodium_memcmp` is linked |
| Symbol visibility | — | hidden + `*_API` (core, peers); export-all, no macro (assets, tools, `usdcc_usd`); export-all + macro on Q_OBJECT classes (ui, `usdcc_usd_ui`, render) |
| Plugin registration | `usdcc_add_plugin` + `usdcc_plugin_activate` | resolvers: `AR_DEFINE_RESOLVER` + static registration, no SDK; fbx: `TF_REGISTRY_FUNCTION`. Deactivate is uneven: viewport_broadcast leaves menu entries whose callbacks use a null `g_state` (`viewport_broadcast/plugin.cpp:209`); rtx leaves its panel type; blender_mesh_tools leaves menu actions and ships a "Debug/Blender Mesh Backend Probe" item (`blender_mesh_tools/src/plugin.cpp:27,62`) |

Smaller ones: strings for what are enums (`m_display.cameraNavigation == "detach"`,
`hydra_viewport_window.cpp:1036`; `RenderDisplay.shading` mapped again at
`render/hydra_final_renderer.cpp:84-96`, duplicating `viewport_render_params.cpp:15-43`);
`std::filesystem` in `shading_preview.cpp`, `mesh_import*.cpp`, `shade_actions.cpp` where
the rest of the UI uses `QDir`; widget pointer members half `= nullptr`, half
uninitialised (`layer_editor_view_panel.h:149-164`); one `open()` + `WA_DeleteOnClose`
dialog (`validation_view_panel.cpp:648`) against about 40 `exec()`.

### 2.3 Duplicated helpers

| Helper | Copies | Where (examples) |
|---|---|---|
| `QString qs(const std::string&)` | 47 files | `ui/src/log_panel.cpp:63`, `usd/src/prim_actions.cpp:54`, `usd/src/usda_view.cpp:116`, `usd/src/share/shared_stages.cpp:55` |
| Path ↔ `QString` | 20, with `u16string`, `generic_u16string` or `cleanPath` (separators differ on Windows) | `ui/src/settings.cpp:40`, `app/pack_installer.cpp:62`, `scripting/src/pack_store.cpp:40`, `scripting/src/validation_rule_files.cpp:27` |
| Free `tr()` shim | 8 | `prim_actions.cpp:52`, `shade_actions.cpp:46`, `layer_actions.cpp:30` |
| Byte-size text | 8, different output | `ui/src/peers_controller.cpp:1868`, `app/app_updates.cpp:86`, `usd/src/asset_picker.cpp:272` |
| `fail` lambda | 29 | three in `ui/src/peers_controller.cpp` (1220, 1567, 1943) |
| Unique child name | 4 | `prim_actions.cpp:952`, `shade_actions.cpp:51`, `mesh_import.cpp:683`, `physics_menu.cpp:84` |
| First `TfError` as a message | 3 | `stage_manager.cpp:28-36`, `:88-92`, `layer_actions.cpp:57-64` |
| `layerName()` | 6 | `primvar_info.cpp:162`, `primvar_edit.cpp:139`, `validation_view_panel.cpp:91`, `dependencies_view_panel.cpp:56` |
| Find bar | 2 | `usda_view.cpp:311-350`, `material_editor_view_panel.cpp:220-274` |
| Modal progress + thread + event loop | 2 | `asset_servers_editor.cpp:184-199`, `asset_environment.cpp:163-183` |
| Default lights | 2 | `hydra_viewport_window.cpp:1839-1858`, `render/hydra_final_renderer.cpp:205-221` |
| Fullscreen-triangle shader | 2 | `selection_overlay.cpp:45-50`, `viewport_overlay_renderer.cpp:63-70` |
| Python bridge, cache id, `"[value]"` state | 2–3 each | `scripted_view_panel.cpp:26,28,138-166`, `scripted_tool.cpp:24`, `scripted_primvar_view.cpp:86-112`, `app_module.cpp:198` |
| Key-file creation | 2 | `peers/src/identity.cpp:122-140`, `node/serve_support.cpp:42-62` |
| Resolver URL parsing, `Endpoint`, host check, `Stack`, `Entry` from headers, `_CreateIdentifier` | 3 each | `plugins/http/src/http_protocol.cpp:36-195`, `plugins/webdav/src/webdav_protocol.cpp:271-390`, `plugins/s3/src/s3_protocol.cpp:573-734`. They differ: http doesn't check the port is numeric and allows `?` |
| Dope Sheet / Curve Editor | near copies | `dope_sheet_view_panel.cpp:573-693`, `curve_editor_view_panel.cpp:672-790` |
| In `main()` | 3–4 each | restart closure (`app/main.cpp:476`, `1382`, `1702`); find-or-open panel (`568`, `631`, `1755`, `1926`); one dialog behind a static `QPointer` (`1254`, `1267`, `1510`) |

### 2.4 What would remove most of it

1. **`usdcc/core/text.h`** (or `ui/qt_convert.h`): `qs()`, path ↔ `QString` with one
   behaviour, byte-size text, first `TfError`.
2. **`ViewPanel::scheduleRefresh()`**: one debounce that also waits while the panel is
   hidden, replacing the seven.
3. **`runOnWorker(context, work, done)`**: the pool + `QPointer` + generation idiom with
   a try/catch, replacing detached threads and nested event loops.
4. **A scope guard** (`ScopeExit`), for the begin/end pairs in §3.
5. **Log and settings rules**, written down and then enforced by grep in CI:
   `USDCC_LOG_*` only (peers and assets bridged through a small logging interface they
   can link), `ui::userDataFolder()` only, `core::Settings` for anything a user sets,
   one OpenUSD namespace style.
6. **`resolver_common`** for the three resolvers' URL, endpoint and entry code.

## 3. Defects and pitfalls

In order of how much they matter.

**Status** (see also "Where things stand" above). Fixed in #183, with tests where one
could show it: 1, 2 (and `AttributeBinding`),
3 (and the cache's directory loops), 4 (ops, batch parts, the host's fingerprint, manifest
sizes, and since the connections still joining, state maps and transfer offers: `Limits`,
PEERS.md §7.2–7.4), 6 (with `core::guarded()` for the worker
threads), 7, 8 (sizes and FBX depth; not the FBX path encoding or the other directory
loops), 9, 10, and from 11 the Outliner's row, the import's replace and the flush before
`quick_exit`; the rest of 11 in #217, but the unsynchronised cross-thread state. 5 too: the fallback is gone; a server without TLS is refused, and plain
http is used only for a server configured with an `http://` URL.

1. **Use-after-free at exit (checked).** `~PeersController` is defaulted
   (`src/cpp/ui/src/peers_controller.cpp:462`) and `m_peers` is its first member, so it
   is destroyed last. `~Peers` (`peers/src/peers.cpp:48-56`) closes every room, which
   emits `closed` into lambdas still connected with `this`: `:1808-1809` writes into the
   destroyed `m_startRooms` for anyone with "Rooms joined at start". Also reads the
   destroyed `m_window` (`:549`) and a deleted `ToastManager` (`:1462`). macOS hides this
   kind of bug. Fix: disconnect the rooms from `this` and reset `m_peers` in the
   destructor.
2. **Undo can stop recording for good (checked).** `UndoManager::apply`
   (`usd/src/undo_manager.cpp:600-609`) calls `beginEdit`, `edit()`, `endEdit` with
   nothing to unwind. If `edit()` throws, the event guard catches it, the session stays
   open, and every later edit on that stage nests: no undo step is pushed again. The
   layer overloads (`:626-662`) leave the recorder pointing at a dead stack object.
   A likely trigger (reported): Deactivate on a prim and its child together
   (`prim_actions.cpp:387-394`), where the child is gone by the time it is reached; that
   USD throws there is not confirmed. A related case (reported): `AttributeBinding` has
   no destructor, so a Property Sheet rebuilt mid-drag leaves an edit open
   (`properties/attribute_binding.cpp:85-97`, `property_sheet.cpp:223-251`). Fix: a scope
   guard in all three `apply` forms; cancel in `~AttributeBinding`.
3. **Busy loop (checked).** `DownloadLock::acquire` (`assets/src/disk_cache.cpp:135-147`)
   does `continue` without sleeping when `create_directory` fails for any reason but
   "exists". With a cache folder that can't be written, the first uncached asset pins a
   core, and every other thread asking for it waits forever. Fix: fail on other errors;
   always sleep before trying again.
4. **Peer input trusted (checked).**
   - `SdfSpecType(entry[6].toInt())` from a peer goes straight to `CreateSpec`
     (`usd/src/share/layer_ops.cpp:487`, `:132`); paths are built from peer strings
     unchecked (`:465`).
   - The parts of a batch are buffered with no cap on count or size
     (`usd/src/share/stage_sync.cpp:195-210`).
   - The host's claimed fingerprint is never tied to its verified key
     (`peers/src/room.cpp:126-143`, `1690-1699`) and becomes a folder name for received
     files (`scripting/src/peers_module.cpp:492`; `ui/src/peers_controller.cpp:1905`), so
     `../` moves the inbox.
   - File sizes are summed without an overflow check (`peers/src/transfer.cpp:177-183`),
     so a wrapped total passes the inbox limit and the disk-space check.
   - Reported: no cap on connections still in the handshake, and Qt buffers 16 MB before
     the 64 KB handshake check (`room.cpp:681-703`); any welcomed member can create
     unlimited state maps (`:1139-1183`); pending transfer offers are unbounded, each one
     a prompt (`transfer.cpp:1137-1250`).
   
   Fix: validate in `decodeOps`, `peerFromJson` and `TransferManifest::fromJson`; cap
   parts, pre-welcome members and state maps.
5. **S3 falls back to plain http (checked).** For a server named by address, one failed
   TLS handshake makes every later signed request go over `http://`
   (`plugins/s3/src/s3_protocol.cpp:424-433`, `:183`). Anyone on the path can cause that;
   payloads are unsigned and a session token goes in clear. Fix: plain http only when
   configured.
6. **Exceptions that end the app from a worker thread.** No try/catch around:
   - the UV pick grid (checked): every face goes into every cell its bounds cover
     (`plugins/uv_view/src/uv_layout.cpp:266-285`); with stacked UVs, 40k faces is about
     1.6 GB and `bad_alloc` leaves the pool thread (`uv_view.cpp:536`);
   - mesh import (reported): detached threads that also capture `&stageManager` and
     `&undo` (`usd/src/mesh_import_actions.cpp:544-567`, `589-617`);
   - reported: `usda_view.cpp:844,1310`, `asset_servers_editor.cpp:193,1423`,
     `asset_settings.cpp:86,109`, `mdl_settings.cpp:44`, `schema_library_editor.cpp:744`,
     `asset_source_refresh.cpp:32`.
   
   Fix: `runOnWorker` (§2.4); cap cells per face in the UV grid.
7. **User data in the install folder on Windows (checked).** `ui/settings.h:15-23` says
   the installer empties `%LOCALAPPDATA%\usdcc` on uninstall and user data goes in
   `usdcc_config`. Five sites in the app use `QStandardPaths::writableLocation` directly:
   `app/main.cpp:672,1544,1581`, `usd/src/share/shared_stages.cpp:965`,
   `usd/src/mdl_settings.cpp:35` (`CacheLocation`, also inside it). Asset folders, render
   network and queue, shared stages and the MDL cache are lost on uninstall. Tests can't
   see it: a test profile moves both folders. *Corrected after the review:* the review
   also listed `node/serve_command.cpp:128` and `node/queue_command.cpp:96`, but the node
   runs under its own application name (`usdcc-node`), so its folder isn't the app's; and
   `peers/src/transfer.cpp:1047` is a default every caller overrides.
8. **Unchecked server and file input.**
   - `std::stoull` on `Content-Length` and listing sizes after checking only the first
     character (checked: `plugins/s3/src/s3_protocol.cpp:394,522`, `webdav_protocol.cpp:82,136`,
     `http_protocol.cpp:84`). A long number throws `out_of_range` into the resolver;
     `stat` and `listPage` aren't under a try. Fix: `std::from_chars`. Same in
     `assets/src/lookup.cpp:333`.
   - FBX (checked): no `node_depth_limit` or memory limit is set on `ufbx_load_opts`
     (`plugins/fbx/src/fbx_reader.cpp:372,408`), and `writeNode` recurses per node, so a
     small crafted file overflows the stack. Reported: `std::filesystem::path` built
     from UTF-8 strings uses the ANSI code page on Windows (`fbx_reader.cpp:72,346`).
   - Reported: a range-for over `directory_iterator(path, error)` still throws on `++`
     (`assets/src/disk_cache.cpp:251,381,458`, `plugin_manager.cpp:504`,
     `pack_store.cpp:333`); `clear()` at `disk_cache.cpp:402` does it right.
9. **Python errors that escape (checked).** `PythonRuntime::Impl::describe`
   (`scripting/src/python_runtime.cpp:347-368`) casts `lineno` with `cast<int>()` and
   catches only `error_already_set`; `raise SyntaxError("m", ("f.py", "x", 0, ""))` sends a
   `cast_error` out. Reported: begin/end pairs with no guard leave the wait cursor, the
   editor link's busy flag (`editor_link.cpp:236-249`) and plugin reloading
   (`plugin_manager.cpp:900-936`) stuck after a throw.
10. **The selection outline renders outside the viewport's try/catch (checked).**
    `SelectionOverlay::renderMask` (`usd/src/selection_overlay.cpp:322-329`) runs its own
    Hydra engine after the block that guards the main `Render()`
    (`hydra_viewport_window.cpp:1881-1913`), which is there because UsdImaging throws on
    a stale material cache. Whether the overlay's engine hits that (it has scene
    materials off) is not confirmed.
11. **Reported, smaller:**
    - Move Up/Down under an Outliner filter sends the proxy row as a source row
      (`outliner_view_panel.cpp:552`).
    - Replace on import removes the old folder before the rename; if that fails both
      copies are gone (`mesh_import.cpp:554-557`).
    - A closed stage stays alive in a viewport: the selection overlay (with a whole
      Hydra engine) and the physics overlay keep it (`selection_overlay.h:72`,
      `physics_overlay.h:34`); a toast action captures one too
      (`asset_environment.cpp:115-126`).
    - `duplicate()` connects `rendererPluginsChanged` permanently, so a duplicated
      viewport snaps back to its first camera when its surface is recreated
      (`viewport_view_panel.cpp:1425-1434`).
    - `makeCurrent()` unchecked before Hydra calls (`hydra_viewport_window.cpp:290,513,901,1366`).
    - `PackInstaller`'s destructor doesn't stop its detached copy thread before
      `remove_all` (`app/pack_installer.cpp:99-111`).
    - `std::quick_exit` without flushing the log (`app/main.cpp:2013-2015`).
    - Vulkan: an exception after `vkAcquireNextImageKHR` leaves the image acquired
      (`plugins/rtx_render_native/src/vulkan_window.cpp:971-1141`); `VkResult` ignored at
      `:848,850,868`.
    - Jolt: the result of `PhysicsSystem::Update` is dropped, so overflowing contact
      buffers silently lose contacts (`plugins/physics_jolt/src/jolt_backend.cpp:196`).
    - Plugin SDK: `Host` is a C++ struct with no size or version field and `api` stays 1
      (`plugin_sdk/include/usdcc/plugin/plugin.h:55-72`); bump it on any change.
    - Unsynchronised cross-thread state: `primvar_views.cpp:228` (a plain `int`
      generation), `rtx_panel.cpp:349` / `rtx_engine.cpp:566`, `fbx_file_format.cpp:89-101`
      (a pointer into a vector after the lock is released).

### Language use

- Zero `[[nodiscard]]`. `Signal::connect` needs it most: a dropped `Connection`
  disconnects at once, silently.
- Zero assertions in usdcc's own code (no `assert`, `Q_ASSERT`, `TF_VERIFY`), and no
  thread check on the UI-thread-only `Settings` and `Signal`, or on the Python bindings
  (`scripting/src/app_module.cpp:138`).
- `noexcept` only on `Signal::Connection`'s move operations (`core/signal.h:56-57`).
- No rule-of-five on several owning structs: `Loaded` (`fbx_reader.cpp:95`), `Session`
  (`rtx_engine.cpp:202`), `Swapchain`/`PresentPipeline` (`vulkan_window.cpp:480,612`).
- Key material is never zeroed (`peers/src/crypto.h:53`, `peers/src/room_private.h:87,91,143`).

## 4. Performance

The renderer is not the main cost. Most of what's below is UI-thread work that grows
with the stage and runs on every change, every frame or every paint.

| # | Where | What it does | Fix | Sure |
|---|---|---|---|---|
| 1 | Outliner: `outliner_view_panel.cpp:364-381`, `usd_prim_tree_model.cpp:133-239` | Any prim resync resets the whole model. `indexForPath` searches the whole tree, so restoring E expanded rows and syncing S selected paths is O((E+S)·N): Select All on 100k prims is about 10¹⁰ visits. `parent()` scans siblings | Path → node hash, row stored in the node, insert/remove per resynced subtree, `setUniformRowHeights(true)` | checked |
| 2 | Viewport frames: `hydra_viewport_window.cpp:2161`, `1182-1222` | A gizmo drag writes (which fires `Stage::changed` → `requestUpdate()`) then calls `renderNow()`: two frames per mouse move. Selection change, display options and target change each `renderNow()` too; one selection change is up to three presents | Mutators mark dirty and `requestUpdate()`; `renderNow()` only for grab and pick | checked |
| 3 | Selection outline: `selection_overlay.cpp:189-330` | The default style is a second full Storm scene, populated synchronously on first selection, rendered every frame (also on converge-only frames); `renderRoots()` walks prototypes × instances every frame | Cache the mask on (view, projection, selection, time, size, stage serial); longer term, take it from the main render (id AOV) | checked |
| 4 | Render-settings gate: `hydra_viewport_window.cpp:1281`, `camera_framing.cpp:170-183` | With resolution "Render Settings" and none on the stage, `stage->Traverse()` runs from `gate()`, `currentFrustum()`, `hudInput()`…: at least five times a frame, and per mouse move | Compute gate, frustum and stage camera once a frame; invalidate on change, time, resize | checked |
| 5 | Property Sheet: `property_sheet.cpp:285-325`, `1736-1761` | Each change to the shown prim (each gizmo mouse move) recomputes the layout signature, re-reads every row (whole arrays), and runs `primvarInfo(scan=true)`, a NaN/range scan of every primvar array. Animated arrays are read whole at 20 Hz | Refresh only the changed properties; `scan=false`; summarise arrays without reading them | reported |
| 6 | Batch edits: `prim_actions.cpp:880-892`, `387-436`, `1053-1058` | Delete, Activate, visibility, Show Only and Apply Schema have no `SdfChangeBlock`: one recomposition and one notice per prim. Delete also reads every relationship and connection in the stage (`dropPointers`, `744-784`); `topMost()` is O(n²) and runs on every drag-move over the Outliner | `SdfChangeBlock`; collect then edit; sort-based `topMost` | checked (no change block) |
| 7 | Dope Sheet paint: `dope_sheet_view_panel.cpp:182`, `722-731` | `isPicked()` per key, before the on-screen test, calls `anim::keysAt` → `GetTimeSamples` per attribute: O(A²K²) USD queries per row per paint, repainted on every time change. Curve Editor: `GetSpline` and two `Get` per key per paint (`curve_editor_view_panel.cpp:281-317`) | Paint from cached keys and a picked set | checked |
| 8 | Hidden panels | Dependencies re-walks the stage (with instance proxies) and rebuilds its tree 100 ms after any resync, visible or not (`dependencies_view_panel.cpp:140-156`, `dependencies.cpp:148-162`). Schema Explorer regenerates HTML per selection change, sometimes traversing the stage (`schema_explorer_view_panel.cpp:311`, `747-765`). Primvar tracker: full `primvarInfo` for up to 100 prims after any change, no path filter (`primvar_views.cpp:125-155`) | `scheduleRefresh()` that waits while hidden; filter by changed paths | checked (Dependencies) |
| 9 | Remote assets: `assets/src/lookup.cpp:35-60` | Each single-file lookup copies its folder's whole listing (`map<string, Entry>`) under a process-wide mutex: N files in a folder is O(N²). No single-flight for listings. Also: `defaultConfig()` copies the whole `Config` per resolve (`context.cpp:193`); `cacheId()` re-hashes per call; `_Resolve`, `_OpenAsset`, `_GetModificationTimestamp`, `_GetAssetInfo` each redo `_Locate` | `shared_ptr<const Listing>`; in-flight map like `DiskCache::ensure` | checked |
| 10 | Peers transfers: `peers/src/transfer.cpp:69-86`, `812-823`, `857-861` | Hashing, resume re-hashing and per-chunk SHA-256 + write on the GUI thread. A block longer than the 30 s silence timeout drops the member, so resuming a big file can loop | Worker thread; incremental resume hash | reported |
| 11 | RTX: `plugins/rtx_render_native/src/stage_bridge.cpp:196-283`, `rtx_engine.cpp:441-453` | Any edit that isn't an `xformOp` flattens, reopens, traverses and exports the stage on the UI thread, then recreates the renderer session. With a selection every frame renders twice | Snapshot on a worker; push attribute edits as transforms are; clean copy only when converged | checked (transform filter) |
| 12 | Collaboration: `share/stage_sync.cpp:145-152`, `share/layer_ops.cpp:527-598` | While dragging, every 50 ms non-token values go through a temp `.usdc` file on disk, both ends. After each 3 s quiet period every peer exports the whole layer to text and hashes it | In-memory value encoding; incremental digest | reported |
| 13 | USDA view: `usda_view.cpp:972-1103`, `1563-1579`, `174-184` | Auto-refresh re-exports the layer (or flattens the layer stack) on the UI thread 500 ms after each burst. Path completion traverses up to 20k prims per keystroke. A multi-GB `.usda` is read whole on the UI thread before the size limit applies | Use the existing conversion worker; cache completion until the next change; read at most the limit | reported |
| 14 | Playblast: `playblast.cpp:40-48`, `90-100` | Spins `processEvents` with no sleep, reading the full frame back on every poll; PNG encoding on the GUI thread | Wait on `frameRendered`; one grab; encode in the pool | reported |
| 15 | Per-frame rebuilds in the viewport | Colour view (vectors of all OCIO displays, settings reads, `TfToken`s) twice a frame (`viewport_render_params.cpp:78-92`); grid geometry on the CPU (`viewport_overlay_renderer.cpp:148-159`); HUD repaints a full-window `QImage` and re-uploads it on any change, about 33 MB at 4K (`hydra_viewport_window.cpp:724-772`); physics overlay re-parses the scene on every `ObjectsChanged` (`physics_overlay.cpp:175-193`) | Cache on a settings revision; static grid VBO; dirty-rect upload; filter by path | reported |
| 16 | Theme: `ui/src/theme.cpp:270-273`, `508-526`, `578-588`, `621-624` | `accent()` reads `Settings` and parses `#rrggbb` per call; `ThemeIconEngine` builds its tint key per icon paint; `tintedImage` calls `color(token)` per pixel; a new engine per `icon()` call decodes and tints up to 8 times | Cache the accent and a theme generation; hoist the tints; pixmap cache | checked |
| 17 | Core: `core/src/settings.cpp:172-179`, `core/include/usdcc/core/signal.h:97-112`, `ui/src/settings.cpp:24-28` | `Settings::find` is a linear scan, done twice per `get<T>`. `Signal` copies its callback list and passes arguments by value: `selectionChanged` copies the selection once per listener (14). `appSettings()` does `mkpath` + a new `QSettings` per call, per chat message | Hash index, one lookup; `const&` arguments; cache the mute lists | checked |
| 18 | Arrays: `value_type_info.cpp:436-472`, `properties/array_editor_dialog.cpp:227-256` | Each element set/insert/remove copies the `VtArray` and detaches it, so paste and remove are O(n²) | Move the array out of the `VtValue`, edit, put back | reported |
| 19 | Startup: `app/main.cpp` before `window.show()` (1903) | Studio configs fetched over HTTP (up to 5 s each), plugin scan, Python start, every plugin's activate, the session's stages: all before the window shows, no splash | Show the window first; load the session after the layout settles | reported |
| 20 | Plugins | Broadcast reads the full-size frame back on the UI thread per frame and converts to NV12 in scalar code; blender_mesh_tools validates with a heap `vector` per face and copies element by element on the UI thread; FBX authors through the composed stage and `push_back`s without `reserve`; each Jolt world owns a 64 MB temp allocator and a thread pool | Broadcast: blit to an FBO no wider than needed, read through a PBO. Blender: hash-based duplicate check, copy arrays whole, validate on the worker. FBX: author at the Sdf level, `reserve`. Jolt: share the allocator and pool | reported |

Small and everywhere: 1,335 `push_back` against 39 `reserve`; `std::string` ↔ `QString`
round trips at every widget edge (958 `toStdString`, 685 `fromStdString`).

## 5. Structure

Files and functions too large to change safely:

| Unit | Size | Split into |
|---|---|---|
| `main()`, `src/cpp/app/src/main.cpp:190-2051` | 1,862 lines | An `AppContext` struct (stage manager, undo, tools, window, panel types, Python, plugins, sessions, workspaces) in place of the capture lists, and files for: command line (240-292), unattended (382-413), panel types (497-653), File menu (806-1186), other menus (1195-1369), peers (1400-1519), render network (1522-1640), dev tools (1643-1773), restore (1813-1859), status bar (1861-1902), shutdown (2004-2050). Hold what the window's children point at in that struct, declared before the window: today `sessions`, `scriptRunner`, `appPacks`, `ruleFiles` are destroyed before the panels that hold raw pointers to them. **Done:** `main()` runs the steps in `app/app_setup.h`, one file each, sharing `app/app_context.h`'s `AppContext`; those four outlive the window, and the hooks are cleared at shutdown (`StaticHooks`) |
| `HydraViewportWindow` | 2,312 + 716 | Camera (922-1321, 2230-2310), frame and engine (215-620, 1759-1990), HUD (621-874), Color By (1619-1712). `renderNow()` alone is 231 lines |
| `PeersController` | 2,147 + 461 | Chat history, shared images, notifications, start rooms, Send to, presence |
| `PropertySheet` | 1,963 | Header, bounds, composition and shader sections; `rebuild()` is 378-643, `buildCompositionSection()` 1034-1302 |
| `app_module.cpp:364-1450` | one 1,090-line module body | `bindUndo`, `bindPanels`, `bindSettings`, `bindMenus`, `bindViewports`, `bindRender`, `bindEvents`, `bindSessions`, as `bindPeers` already is |
| `AssetServersDialog::build()`, `asset_servers_editor.cpp:236-856` | 620 lines | One builder per tab |
| `UsdaView` | 1,886, about 80 members | Text source + conversion worker, find bar, edit session, link navigation |
| `script_editor_side_panel.cpp` | 1,804 | Tabs and session, run and output, ruff, plugin project browser |
| `Room::Impl`, `Transfer::Impl` | — | Host and joiner (sender and receiver) in one struct each |
| `RenderSettingsViewPanel` constructor | 427 lines (`render/render_settings_view_panel.cpp:89-516`) | A table of settings |

Also over 200 lines: `defineViewportDisplaySettings` (`viewport_display.cpp:288-642`),
`populateOptionsMenu` and `makeDisplayDialog` (`viewport_view_panel.cpp:1972-2271`,
`119-408`), `populatePrimMenu` (`prim_context_menu.cpp:139-353`), `workspace::apply`
(`ui/src/workspace_applier.cpp:297-589`), `makeEditor` (`ui/src/settings_dialog.cpp:296-575`),
`VulkanWindow::present` (`vulkan_window.cpp:934-1142`).

## 6. Build and tooling

### Warnings and static analysis

No compiler warnings are turned on (clang-tidy came after the review, below), and the
first step is a prerequisite: OpenUSD's include folder is added
as a plain include (`src/cpp/usd/CMakeLists.txt:118`), so any warning in its headers is
reported in every usdcc file. Make it `SYSTEM` (MSVC: `/external:I` with
`/external:W0`). Then, with the noise expected from greps:

- **GCC and Clang:** `-Wall -Wextra -Wshadow -Wnon-virtual-dtor -Woverloaded-virtual
  -Wimplicit-fallthrough -Wold-style-cast -Wformat=2`. Old-style casts and unused
  parameters are already near zero; `-Wsign-compare` perhaps 100–200 sites; `-Wshadow`
  moderate. Leave `-Wconversion` for later: Qt's `int`/`qsizetype` mixing gives
  thousands.
- **MSVC:** `/W4 /w14265 /w14263 /w15038`, at first with `/wd4244 /wd4267`.
- **clang-tidy:** added on master after this review ([CLANG_TIDY.md](CLANG_TIDY.md)):
  `.clang-tidy` with bug checks the code passes, as errors, `tools/tidy.py`, and a step in
  the Linux CI job. Checks this review would add next, as their findings are cleared:
  more of `bugprone-*`, `performance-*` (`for-range-copy` about 5 findings,
  `unnecessary-value-param` about 52 candidates), `concurrency-mt-unsafe`,
  `cppcoreguidelines-special-member-functions` (100+ to start),
  `cppcoreguidelines-pro-type-member-init`, `readability-function-size` at 200 lines.
  Not `cppcoreguidelines-owning-memory` (1,679 Qt-parented `new`) or
  `readability-identifier-naming`. *Since:* CLANG_TIDY.md §4 step 4 added the rest of
  `bugprone-*` but six, `performance-for-range-copy` and
  `cppcoreguidelines-pro-type-member-init`, and says why the others are left out; and CI
  builds with warnings as errors (BUILD_OPTIONS.md §13).
- **clazy level 1:** would be quiet; worth having to keep it that way.
- **clang-format:** with a config that matches the code as it is, so the first run is
  small; blender_mesh_tools is visibly formatted differently.
- **Grep rules in CI** for the rules in §2.4 that no tool knows: `QStandardPaths::writableLocation`
  outside `ui/src/settings.cpp`, `qWarning`, `TF_WARN` outside the bridges, a new `QString qs(`.

### Compile time

- PCH (`USDCC_USE_PCH`, `CMakeLists.txt:288`) covers `usdcc_usd`, tools, render, ui,
  `usdcc_usd_ui` and the tests, not scripting (9 files include pybind11), peers, assets,
  app, node or any plugin.
- `plugin_sdk/include/usdcc/plugin/plugin.h:14-28` includes 15 usdcc headers, so every
  plugin file compiles `hydra_viewport_window.h` (716 lines, 9 OpenUSD headers including
  `pxr/imaging/hd/command.h`). 45 files in `usd` include it directly or through
  `viewport_view_panel.h`. Fix: forward declarations or a pimpl there; split `plugin.h`.
- `undo_manager.h` is included by 120 files and brings `QUndoStack`, `sdf/layer.h` and
  `share/layer_ops.h`; most need only `UndoManager*`. `stage_manager.h` (150 files) brings
  `pxr/usd/usd/stage.h`.
- `CMAKE_AUTOMOC`/`AUTOUIC` are on for every target (`CMakeLists.txt:37-39`) though there
  are no `.ui` files and several targets have no Qt.
- No compiler launcher (ccache/sccache), no unity build, no `CMakePresets.json`.

### Layering

- The library graph is acyclic: core, assets, peers → `usdcc_usd` → tools / `usdcc_ui` →
  `usdcc_render` → `usdcc_usd_ui` → scripting → app. The folders are not: `src/cpp/usd`
  holds three libraries under one include prefix, `usd` ↔ `ui` include each other
  (172 / 7), and so do `usd` ↔ `tools` (9 / 9). Nothing stops a `usdcc_usd` file from
  including a `usdcc_usd_ui` header.
- `usdcc_usd_ui` is 120 files and 68k lines in one flat folder. A natural split: viewport
  and Hydra, properties, render panels, share, asset servers and picker, USDA, primvars,
  material/schema/validation. Six of its files have no Qt and belong in `usdcc_usd`:
  `light_gizmos`, `camera_gizmos`, `viewport_gizmos`, `physics_overlay`,
  `viewport_render_params`, `time_axis`.
- `core/export.h` defines the macros of modules above it.
- Export-all on a 68k-line DLL heads towards MSVC's 65,535-export limit (LNK1189). Not
  measured.

## 7. Done well

Worth copying where the code above doesn't:

- **Shade graph model** (`usd_shade_graph_model.cpp:82-185`, `310-340`): notices filtered
  by path, one coalesced read, a structural signature so the scene is rebuilt only when
  it changes, no rebuild during a mouse gesture.
- **Validation** (`validation_run.cpp:242-296`): time-boxed adaptive batches with
  progress and cancel, a real item model, regexes compiled once.
- **Worker to UI** (`render_view_panel.cpp:332-370`, `asset_picker.cpp:815-875`):
  `QPointer` + generation + queued invoke, a cancel token, a try/catch, a "do it again"
  flag that coalesces.
- **`SceneCountJob`** (`viewport_view_panel.cpp:1238-1292`): stage work in 8 ms slices.
- **USDA conversion** (`usda_view.cpp:699-896`): asks first above a size, cancels,
  rejects stale results, cleans up after a crash, waits at quit.
- **Edits checked before they land**: USDA text is parsed into a scratch layer first and
  written with `QSaveFile` (`usda_view.cpp:1733-1763`).
- **peers limits** in one `Limits` struct with a token bucket; `isSafeTransferPath`,
  `noLinksUnder` and a per-file SHA-256 before the rename into place; sockets never
  deleted in their own handlers.
- **assets**: `Result<T>` that keeps Missing and Unreachable apart, callbacks copied
  under the lock and called outside it, single-flight downloads, `.part` then rename,
  cache names from hashes only, a curl handle per thread with keep-alive.
- **blender_mesh_tools' C ABI** (`backend/mesh_api.h`): an `abi` field, an opaque result
  freed in its own library, exceptions stopped at every entry point.
- **RTX presentation** never blocks the UI thread, and the viewport broadcast has real
  backpressure (one encode at a time, latest frame only, a byte budget per watcher).
- **GL lifetime** in the viewport: released on `SurfaceAboutToBeDestroyed` with the
  context current, and the reason written down (`hydra_viewport_window.cpp:103-123`).

## 8. Order of work

Each step is one or more PRs of its own.

1. **Done** (#183, #199). **The defects in §3**, items 1–9. Each is small and can have a test: the exit
   use-after-free under Guard Malloc or ASan, the undo guard with an edit that throws,
   the peer decoders with bad input, the lock with a read-only cache folder.
2. **Done** (#185, #195, #198, #234). **Warnings**: OpenUSD as `SYSTEM`, the GCC/Clang/MSVC sets above, fixing what they
   find; then more clang-tidy checks, and clang-format.
3. **Done but the grep rules** (#190, #191, #192). **The shared pieces in §2.4**, deleting the copies as each lands, and the grep rules
   in CI.
4. **Done** (#184, #186, #188, #189, #191, #193). **Performance, in this order**: the Outliner model (§4 item 1), viewport frame
   scheduling and the selection outline (2–4), the Property Sheet (5), change blocks
   (6), panels that wait while hidden (8), the Dope Sheet (7).
5. **Done for `main()`, the rest is open.** **Splitting** `main()`, `HydraViewportWindow`, `PeersController` and `PropertySheet`,
   and moving `usdcc_usd_ui` into subfolders.
