# MCP Server

An MCP server inside usdcc, so an AI client (Claude Code, Claude Desktop, Cursor, …) can see and
drive the running app: read its stages, look at the viewport, and edit, with every edit undoable.

**Status:** investigated 2026-11-16. Phase 1 of §8, the server and the reading tools, and phase 2,
editing, were built 2026-12-26, and phase 3, the menu and plugins' tools, 2026-12-27: §12 to §14 say
what is there, what differs from the plan and what wasn't checked. **An AI client can look; with Full
access, which is off until the user chooses it, it can also edit, run Python and use the menu.**
Claude Desktop (phase 4) is missing. Facts about MCP come from the specification's 2026-07-28
revision (§10).

## 1. Goal

- **See:** the open stages, the selection, a prim's attributes, the layer stack, the log, and a
  picture of the window or a viewport.
- **Do:** run Python in the app's interpreter, where `pxr` and `usdcc.*` already reach everything a
  script can ([SCRIPTING.md](../done/SCRIPTING.md) §4.1). One call is one undo step, like one Run.
- **Stay in control:** off until turned on, this machine only, an access level, and every call
  visible in the Log panel. A token may come later (§7).
- **Also for building usdcc itself.** An agent working on this repository can start the app with a
  test profile and check its change by state and screenshot. Several plans here end with "the
  Windows session was locked, so it wasn't looked at"; a capture through the app doesn't need the
  screen (§3).

**Exit criterion:** from Claude Code, connected to a running usdcc: "open `cube_and_sphere.usda`,
make the cube twice as big, and show me". The viewport picture comes back, and one Edit > Undo in
the app reverts the change.

## 2. What MCP asks for today

The current revision, **2026-07-28**, made the protocol stateless, which makes a server much
smaller than it was a year ago:

- **One endpoint, POST only.** Each JSON-RPC request is its own POST, and the reply may be one
  plain JSON object. No session, no `initialize` handshake, no GET stream.
- **Each request names its version** in `_meta` and in the `MCP-Protocol-Version` header. The
  server checks that `Mcp-Method` and `Mcp-Name` match the body (400, error -32020, if not).
- **`server/discover` is required:** versions, capabilities, name, and `instructions` for the model.
- **Results carry `resultType`**, and lists carry `ttlMs` and `cacheScope`.
- **Security the spec requires:** an invalid `Origin` is refused with 403; bind to 127.0.0.1; it
  "should" authenticate.
- **Cancelling** is the client closing the reply's connection.
- **Deprecated or moved out,** so not built: Logging, Sampling, Roots, HTTP+SSE. Tasks, for long
  jobs, are now an extension.
- **Older clients** (2025-11-25 and before) open with `initialize`. A server may serve both; a
  server that doesn't just fails for them, with no fallback. Claude Code 2.1.355 opens with
  `server/discover`, in the 2026-07-28 form (*measured 2026-12-26*).

There is **no official C++ SDK** (TypeScript, Python, Go, Kotlin, Swift, Java, C#, Ruby, Rust and
PHP have one). The Python SDK is `mcp` 2.3.0, which needs pydantic, starlette, uvicorn, anyio,
httpx2, pyjwt, opentelemetry-api, jsonschema, sse-starlette, and pywin32 on Windows.

## 3. What usdcc already has

| Need | There today |
|---|---|
| Everything a tool does | The embedded interpreter with `usdcc.usd`, `usdcc.app`, `usdcc.tools`, `usdcc.settings`, `usdcc.physics`, and `pxr` |
| One undo step per call | `ScriptRunner`: a global edit around a run, "(failed)" when it raised |
| A run's output | `RunCapture`, a log sink attached for the run (a header of its own, `run_capture.h`, since the VS Code link) |
| The log | `LogHub::snapshot()`, 10 000 records with a sequence number each |
| A picture without the screen | `captureWindowPreview()` and `HydraViewportWindow::grabFrame()` ([SESSIONS.md](../done/SESSIONS.md) §6.2) |
| HTTP | `Qt6Network.dll` is already built by vcpkg (a default feature of `qtbase`). Peers links it since, and its `PageServer` (`src/cpp/peers/src/page_server.cpp`) is an HTTP server written by hand |
| JSON | `QJsonDocument`, used in nine files |
| A clean profile | `USDCC_TEST_PROFILE` moves settings, plugins and layouts |
| Calls without dialogs | The bindings (`app_module.cpp`, `usd/python`) open no message box or file dialog; `load_session(discard_unsaved=False)` refuses instead of asking. A plugin's menu action still can |

## 4. What's missing

1. **A server:** the endpoint, the protocol, and the list of tools (§5).
2. **A way onto the main thread.** Scripts, stages and widgets are main-thread only
   ([SCRIPTING.md](../done/SCRIPTING.md) §3.3). Requests arrive on another thread and are queued.
3. **`ScriptRunner` returning what happened:** the output, the traceback, the last expression's
   value and the undo steps, with the step's name given by the caller. `RunCapture` moves out of
   the Script Editor to be shared. Partly there since the VS Code link
   ([VSCODE.md](../done/VSCODE.md)): `ScriptRunner::execute()` takes the step's name and returns a
   `Result` with the error and the number of undo steps, and `RunCapture` is shared. *Built in
   phase 2:* `ScriptRunner::runAsOneStep()` for work that isn't a script, and the last expression's
   value, which `run_python` takes itself (`_mcp_tools.py`).
4. **Python couldn't ask for** a picture, the log's records, the menu's actions, or whether a
   dialog is open. *Built in phase 1:* `usdcc.app`'s `window_picture()`, `Viewport.picture()`,
   `panel_picture()`, `panels()`, `menu_actions()` and `open_dialog()`, and `usdcc.log.records()`
   (`look_module.cpp`).
5. **Stopping a script.** There is none ([SCRIPTING.md](../done/SCRIPTING.md) §10), and an AI will write a
   loop that doesn't end. `PyErr_SetInterrupt()` can't be used: the runtime starts Python with
   `install_signal_handlers = 0`. `PyThreadState_SetAsyncExc()` on the main thread's state, from
   the server's thread, raises between two bytecodes; it can't break a long call into C++ (a stage
   open). *Not tried yet.* It would give the Script Editor its Stop button too. Built since
   another way, for the VS Code link: `PythonRuntime::stop()` asks through `Py_AddPendingCall`,
   so a run stops between two bytecodes. The Script Editor has no Stop button yet.
6. **Settings, a command-line switch and a status-bar mark** (§7).
7. **A stdio bridge,** for clients that only start a local program (§6).

## 5. Design

### 5.1 The server is C++, the tools are Python

**`usdcc_mcp`** (new, static, in the exe like the scripting libraries; Qt Network): the endpoint,
JSON-RPC, the checks of §2, the queue. It is small because of §2: a POST in, a JSON
object out.

**Not the Python SDK,** although it is the official one:

- **It would bring about fifteen packages** into the one environment all plugins share
  ([PYTHON_PACKAGES.md](../done/PYTHON_PACKAGES.md)): pydantic's compiled core, pywin32, a web server. A
  plugin pinning another pydantic would then be refused, or refuse the server.
- **Packages are never installed at startup** and need a restart, so the feature wouldn't work
  out of the box.
- **It needs a second event loop on a Python thread** inside the embedded interpreter, plus a way
  back to the main thread that today only PySide gives.

The price: the protocol is written by hand and followed by hand when it changes. The official
conformance suite (§9) is the check.

**Tools are Python functions,** in a new `usdcc.mcp` module, on top of `pxr` and `usdcc.*`:

```python
import usdcc.mcp

@usdcc.mcp.tool(read_only=True)
def list_prims(root: str = "/", depth: int = 2, type: str = "", limit: int = 200, stage: int | None = None):
    """The prims under `root`: path, type, kind, active, child count."""
    ...
```

- **Listing and inspecting prims is a few lines of `pxr`** and would be many in C++.
- **The name, description and input schema come from the function:** its signature and docstring.
- **A plugin can add its own tools** the same way (V-Ray: `render`), attributed to it and removed
  by a reload, like `add_menu_action()` ([PLUGINS.md](../done/PLUGINS.md) §2).
- **A tool returns** something JSON can hold, or `usdcc.mcp.Image(bytes, "image/png")`. An
  exception becomes a result with `isError` and the traceback, so the model can correct itself.

### 5.2 Threads

```
client ──POST──▶ server thread ──queued──▶ main thread: one call at a time
                 (always answers)           global edit → tool → end edit → result
```

- **The server has its own thread,** so it still answers while the main thread runs a script:
  `server/discover` and `tools/list` at once, and a second call with "busy: running <name>".
- **One call at a time.** One that arrives while another MCP call runs waits for it, up to 32 of
  them, as Claude Code sends several reading calls at once. One that arrives inside a running script
  (a script pumping events) is refused as busy.
- **A timeout** (`timeout_s`, 60 by default) stops the call with the interrupt of §4 item 5, as
  closing the connection does. A call inside one long operation, or that waits for the user, can't
  be: the reply says that it is still running, and why (§13).
- **Dialogs.** Queued calls are also delivered while a modal dialog runs its own event loop, where
  a script could close the stage the dialog is about. So while one is open
  (`QApplication::activeModalWidget()`), only the reading tools and the screenshot work, and the
  rest answer "usdcc is showing a dialog: <title>". So they do while a menu is open or the user drags. A script that opens one itself waits for the user, and
  the timeout says so.

### 5.3 Undo

Every tool not marked `read_only` runs in one global edit, as `ScriptRunner` does. The step is
named by the call: `run_python` takes a `description` ("Scale the cube"), shown as
"AI: Scale the cube" in Edit > Undo. A failed call leaves "… (failed)", and one Undo reverts it
([SCRIPTING.md](../done/SCRIPTING.md) §4.3).

### 5.4 The tools

Few on purpose: every tool's description is sent to the model with every conversation.

| Tool | Does | Phase |
|---|---|---|
| `get_app_state` | Version, stages (id, file, unsaved), current stage, selection, time and range, tool, viewports and renderers, workspace, undo and redo texts, an open dialog, busy | 1 |
| `list_prims` | Prims under a path to a depth, by type or name, in pages | 1 |
| `get_prim` | Type, schemas, metadata, attributes (value shortened, authored or not, time samples), relationships, variant sets, arcs, world bounds | 1 |
| `get_layers` | The layer stack, the edit target, unsaved layers | 1 |
| `get_log` | Records since a sequence number, from a level up | 1 |
| `screenshot` | The window, a viewport or a panel as an image, scaled down to a longest side | 1 |
| `python_api` | The signatures and docstrings of a `usdcc` module, read from the running app, so it matches the build and its plugins | 1 |
| `run_python` | Runs code as one undo step. Returns the output, the last expression's value, the traceback, warnings logged meanwhile, and the undo steps | 2 |
| `validate_stage` | `usdcc.validation.run()` ([VALIDATION.md](../done/VALIDATION.md) §9): the findings by severity and rule, in pages | 2 |
| `undo`, `redo` | The current stage's stack | 2 |
| `list_actions`, `invoke_action` | The main menu's entries by path, with enabled and checked; triggers one. Reaches what has no Python API, such as the Mesh menu | 3 |
| `import_asset` | File > Import... for a path: `usdcc.usd.import_asset()` ([MESH_IMPORT.md](../done/MESH_IMPORT.md) §10), returning the new prim, the files written and the warnings. Added 2026-11-30, as importing is a dialog and a worker thread that `run_python` can call but a model rarely gets right | 2 |

**No `set_attribute`, `create_prim`, `select`, `open_stage` tools at first.** Each is one line in
`run_python`. They come later if transcripts show the model getting them wrong (§11 #7).

`server/discover`'s `instructions` tell the model the few things it can't guess: stages are
`pxr.Usd.Stage`s from `usdcc.usd.current_stage()`, edits are undoable, look with `screenshot`
after changing something, ask `python_api` before guessing a function.

## 6. Reaching it

- **`http://127.0.0.1:47811/mcp`** (the port is a setting). A second usdcc finds it taken and uses
  the next free one.
- **Each running app writes** (phase 4) `%LOCALAPPDATA%/usdcc_config/mcp/<pid>.json`: port, pid, version, started.
  A test profile has its own folder, so test runs and the real app don't find each other.
- **Both eras.** The 2026-07-28 form, and the older `initialize` opening without a session, which
  is a few more replies (§11 #3).
- **Clients that speak HTTP,** such as Claude Code:

  ```bash
  claude mcp add --transport http usdcc http://127.0.0.1:47811/mcp
  ```

- **Clients that only start a program** (Claude Desktop's local servers are stdio): a small
  console program, **`usdcc-mcp.exe`**, since `usdcc.exe` is a GUI program without standard
  streams. It passes lines between stdin/stdout and the app's endpoint, finds the app through the
  files above, and can start usdcc when none runs. It also outlives a
  crash of the app, so the client is told "usdcc isn't running" instead of losing its server.

## 7. Safety

**`run_python` is the user's full rights:** files, network, processes. That is what a script has
too, but here the text comes from a model, and the model reads stages. A USD file from elsewhere
can hold text written to steer it. Nothing in the app can rule that out, so:

- **Off by default.** Edit > Settings > AI: **Let AI clients connect** (`Mcp/enabled`), the port
  (`Mcp/port`), and the access level (`Mcp/access`). `usdcc --mcp[=read|full]` turns it on for one run without changing the
  setting, for test runs.
- **Two access levels:** **Read only**, the default (the tools marked `read_only`), and **Full** (everything).
  Tools are marked read-only or not in `tools/list`, so a client can ask before the others.
- **Loopback only.** A web page in a browser can reach 127.0.0.1 too. So `Origin` has to be this
  machine's when there is one, `Host` has to name this machine (a page whose own name was pointed at
  127.0.0.1 passes every check but this), and `Content-Type: application/json` is required. **Copy
  Client Setup** in the settings copies the line of §6.
- **No token, for now** (*decided 2026-12-26*). **So any program on this machine can read what is
  open in usdcc, one of another user's too, and with Full access run Python with the user's
  rights;** the settings' descriptions say so. **A token may be added later:** a bearer token, made
  once per profile, with **Copy** and **New Token** in the settings, and a `--header` in the line of
  §6. Phase 2 was built without one, as decided; **decide it again before a release has Full access.**
- **Seen:** every call is a record with the source `mcp` in the Log panel (tool, client name,
  time taken); a mark in the status bar while a client has called in the last minute; a toast
  the first time a client connects in a run.
- **Never from a stage or a plugin:** only the setting or the switch turns it on.

## 8. Phases

| Phase | Builds | Exit |
|---|---|---|
| **1. Server, reading** *(done, §12)* | `usdcc_mcp`, both eras, `Origin` and `Host`, the queue, settings and `--mcp`, `usdcc.mcp`, the bindings of §4 item 4, the phase 1 tools | Claude Code describes an open stage and shows its viewport, with the screen locked (*not checked locked*) |
| **2. Editing** *(done, §13)* | `ScriptRunner` results, `run_python`, undo and redo, access levels, the dialog rule, timeout, the interrupt, the status-bar mark | §1's exit criterion |
| **3. Menu and plugins** *(done, §14)* | `list_actions`, `invoke_action`; tools from plugins, shown in View > Side Panels > Plugins | A plugin's tool is called; Mesh > Triangulate runs from a client |
| **4. stdio bridge** | `usdcc-mcp.exe`, the instance files, starting the app, the deploy | Claude Desktop drives a deployed usdcc |

1 → 2 in order; 3 and 4 need only 1.

**Later:** mouse and keys sent to a widget, for checking a tool's drag (the "not checked" of
[PLUGINS.md](../done/PLUGINS.md) §5); the tasks extension for bakes and renders; stages as resources with
change notices; structured edit tools.

## 9. Build and testing

- **`src/cpp/mcp/`** (namespace `usdcc::mcp`), `src/python/usdcc/mcp.py`, and later
  `src/cpp/mcp_bridge/`. `tools/deploy.py` adds Qt's network DLLs.
- **Tests,** in `usdcc_python_tests`, posting JSON to the server in the same process:
  - both openings; a header that doesn't match (400, -32020); an unknown method (404); a wrong
    `Origin` or `Host` (403); GET (405);
  - Read only doesn't list or run `run_python`;
  - `run_python` is one named undo step, and a raising one is a "(failed)" step with its traceback
    in the result;
  - `screenshot` returns a PNG of the offscreen window;
  - calls during another and during a script, and one during a dialog, follow §5.2;
  - a plugin's tool appears, and leaves on reload.
- **The official conformance suite** against `usdcc --mcp`, and the MCP Inspector by hand.
- **In the app,** with a test profile: §1's exit criterion from Claude Code.

## 10. Sources

- [Changes in 2026-07-28](https://modelcontextprotocol.io/specification/2026-07-28/changelog),
  [Streamable HTTP](https://modelcontextprotocol.io/specification/2026-07-28/basic/transports/streamable-http),
  [versions and both eras](https://modelcontextprotocol.io/specification/2026-07-28/basic/versioning)
- [The official SDKs](https://modelcontextprotocol.io/docs/sdk); [`mcp` on PyPI](https://pypi.org/project/mcp/)
- [Local servers in Claude Desktop](https://support.claude.com/en/articles/10949351-getting-started-with-local-mcp-servers-on-claude-desktop)

## 11. Open questions

| # | Question | Answer |
|---|---|---|
| 1 | The server in C++, or the Python SDK in the interpreter? | C++ (§5.1). The stateless revision made it small, and the SDK's packages would sit in the plugins' environment. *Built so* |
| 2 | Qt's `QHttpServer` (the vcpkg port `qthttpserver`, a new module to build), or HTTP by hand on `QTcpServer`? | By hand: Qt HttpServer is GPL-3.0 only, which the BSD-3-Clause release can't ship ([RELEASE.md](../RELEASE.md) §6). *Built so* |
| 3 | Serve the older `initialize` opening too? | Yes, without sessions: 2025-11-25 and 2025-06-18. Claude Code no longer needs it; Cursor and others weren't checked. Drop it once nobody does. *Confirmed 2026-12-26* |
| 4 | A token on loopback, or none for ease? | **None for now** (*decided 2026-12-26*), maybe later. Open again before a release has Full access (§7) |
| 5 | The access level when first turned on | Read only. *Confirmed 2026-12-26* |
| 6 | `run_python`'s variables | Fresh for each call; `keep_variables` uses a namespace of the server's own, not the Script Editor's. *Built so* |
| 7 | Structured edit tools (`set_attribute`, …)? | Not at first (§5.4). *Built so* |
| 8 | Built in, or a plugin? | Built in. The queue, the access level and the status bar belong to the app, and a plugin shouldn't be able to open this door. A studio can leave it out of its build (`USDCC_BUILD_MCP`) |
| 9 | The default port | 47811, a setting. macOS's `/etc/services` has nobody there, and Viewport Broadcast has 47810. It is inside Linux's range for outgoing connections, so it can be taken there by chance; then the next one is used. *Confirmed 2026-12-26* |

## 12. Phase 1 as built

**Turning it on:** Edit > Settings > AI > **Let AI clients connect**, or `usdcc --mcp` for one run.
Then **Copy Client Setup**, and the line it copies in a terminal, once.

| Piece | Where | Notes |
|---|---|---|
| HTTP | `src/cpp/mcp/src/http_server.h` | One request per connection, then it's closed. Limits: 16 KB of headers, 4 MB of body, 10 s to send it, 64 connections waiting. Tries 16 ports from the setting's |
| The protocol | `protocol.h` | Request in, reply out, with no state and no sockets. Both openings |
| Calling Python | `python_tools.h` | The list of tools is kept as text for the server's thread, and told again when it changes |
| The server | `usdcc/mcp/mcp_server.h` | Its own thread for the above; calls are queued to the main one. A call whose client has gone by the time it would run is dropped |
| Settings and `--mcp` | `usdcc/mcp/mcp_service.h` | `Mcp/enabled`, `Mcp/port`, and Copy Client Setup, whose line says where it listens. Turning it on or off applies at once |
| Tools | `src/python/usdcc/mcp.py`, `_mcp_tools.py` | `usdcc.mcp.tool`, `Image`, `ToolError` (a message for the model without a traceback), `tools()`, `remove_tool()`; the seven tools of phase 1 |
| Left out of a build | `USDCC_BUILD_MCP`, on by default | [BUILD_OPTIONS.md](BUILD_OPTIONS.md): no server, no Settings > AI, no `--mcp`. `usdcc.mcp` can still be imported, so a plugin with tools loads |
| Tests | `tests/mcp_server_test.cpp` | Over real HTTP, in `usdcc_python_tests` |

**What differs from the plan:**

- **No token,** and `Host` is checked as well as `Origin` (§7).
- **Calls wait for each other** instead of being refused (§5.2).
- **Only tools marked `read_only` are offered with Read only,** wherever they come from: another is
  neither listed nor run. `--mcp` doesn't beat a studio that has locked the setting off
  ([STUDIO_CONFIG.md](../done/STUDIO_CONFIG.md)).
- **A plugin's tools already work,** and go when it is reloaded.
- **Every open stage has an id,** which each tool takes as `stage`.
- **Answers are JSON as text,** without `structuredContent` and an output schema.
- **An error in the arguments is a result with `isError`,** which the specification asks for so that the
  model can correct itself.

**Not there yet,** and listed under a later phase: the files that say which apps run (4).

**Checked in the app** (macOS arm64, 2026-12-26, a test profile, Claude Code 2.1.355):

- **The exit criterion, but for the locked screen:** asked to, Claude Code described
  `cube_and_sphere.usda`, took the viewport's picture and said what was in it.
- **With the app's window on another Space, behind a full-screen app:** the pictures of the viewport
  and of the whole window are complete, and a color changed by a script after that is in the next
  picture. Phase 2 needs just that.
- **A second usdcc** gets port 47812, and each answers for its own stages.
- **The app quits cleanly** while the server runs.

**The official conformance suite** (`@modelcontextprotocol/conformance` 0.2.0, 2026-12-26, the same
machine) found two mistakes, both in telling the two forms apart, and both corrected:

- A 2025-11-25 request that also had an `Mcp-Method` header was refused with 400. The version header
  decides.
- `initialize` with the `_meta` of 2026-07-28 got the older opening. That revision has no such method,
  so it is a 404.

The suite is made for a server that has everything: it calls tools by fixed names (`test_simple_text`)
and has no way to say what a server doesn't offer, so it can't pass as a whole here. It was run on
usdcc as it is, and again with three of its tools (text, image, error) added by a script:

| Scenarios | 2026-07-28 | 2025-11-25 | 2025-06-18 |
|---|---|---|---|
| Passed, with the three tools | 9 | 7 | 6 |
| No failure, but only warnings or nothing to check | 4 | 3 | 1 |
| Failed: something usdcc doesn't offer | 37 | 23 | 20 |

- **Passed:** `tools/list`, calls that return text, a picture and an error, the header checks (14 of
  14), `Host` and `Origin`, `initialize` and `ping`. `server-stateless` passes 21 of its 25 checks; the
  other four need tools that ask the client something or send it log messages. `caching` passes for
  `tools/list`, the only one of its lists there is.
- **Failed, every one for a feature that isn't there:** resources, prompts, completion, log messages to
  the client, progress, sampling, elicitation and other questions to the client, the tasks extension,
  sound and embedded resources in a result, parameters sent as headers, and a tool with a JSON Schema
  written by hand (`usdcc.mcp` makes it from the signature).
- **One pass says little:** `input-required-result-validate-input` counts any error as the right
  answer, and here it is "Unknown tool".

**Not checked:**

- **A locked screen.** A viewport whose window isn't exposed doesn't draw: its picture is its last
  frame, and `finished` in `screenshot`'s answer says whether the renderer was done. In a picture of
  the window such a viewport is left black, and the Material Editor's preview empty
  (`captureWindowPreview()`).
- **The MCP Inspector.**
- **Windows and Linux,** and any client but Claude Code.
- **A build with `USDCC_BUILD_MCP=OFF`** was only compiled, the app's own sources, not linked or
  started. CI builds one after a merge.

## 13. Phase 2 as built

**Turning it on:** Edit > Settings > AI > **Access** > Full, or `usdcc --mcp=full` for one run. Read only
stays the default, and changing it applies at once, to a call that already waits too.

| Piece | Where | Notes |
|---|---|---|
| Access | `mcp_server.h` (`Access`), `mcp_service.h` (`Mcp/access`) | With Read only, a tool that edits is neither listed nor run, and a client that asks for one by name is told where the user can allow it. A studio that locks the setting to Read only beats `--mcp=full` |
| The undo step | `ScriptRunner::runAsOneStep()`, `usdcc.mcp._step()` | Any tool not marked `read_only`, a plugin's too: "AI: " and its `description` argument, else the tool's name. `undo` and `redo` are no step |
| Its report | `mcp_server.cpp` | A second text after the tool's own answer: `undo_steps`, `undo_step` and `output`, what it printed and logged (the last 40,000 characters) |
| Tools | `_mcp_tools.py` | `run_python`, `undo`, `redo`, `import_asset`; and `validate_stage`, which reads, so Read only has it too |
| Stopping | `PythonRuntime::stop()`, asked for by the server's thread | When the time is up, or the client closes the connection. Only the call it is meant for, never a script after it |
| The user first | `openDialogText()` (`user_dialog.h`, shared with the editor link), `ScriptRunner::isMidEdit()` | No editing call while a dialog or menu is open, or during a drag |
| The mark | `usdcc/mcp/client_mark.h` | "AI: Claude Code" in the status bar for a minute after a call, with the last one in its tooltip. A click opens Settings > AI |
| The log | `mcp_server.cpp` | An editing call is written before it runs, with its code, so it is there after a crash too |
| Tests | `tests/mcp_server_test.cpp` | Over real HTTP: each of the above |

**What differs from the plan:**

- **The timeout stops the call.** The plan let it run on and only said so. A model does write a loop that
  doesn't end, and then nothing could end it but killing the app, with the user's unsaved work: the main
  thread is busy, so no button works. What the call did until then stays, as a "(failed)" step to undo.
  A longer job asks for a longer `timeout_s`, up to an hour.
- **Two calls can't be stopped:** one inside a single long operation (opening a big stage, `time.sleep()`)
  stops when that returns, and one that opened a dialog waits for the user. After the timeout the client
  is told which it is, and `get_log` says how it ended.
- **Only a tool with a `timeout_s` parameter has a timeout.** An import or a validation doesn't: stopped
  halfway, or right after it was done, it would only look failed.
- **`undo` says what it undid,** and its description asks the model to leave the user's own steps alone.
  They are in one history, selections included.

**Checked in the app** (macOS, 2026-12-26, a test profile, `--mcp=full`, Claude Code 2.1.355):

- Claude Code was asked to open a stage, make its cube twice as big and show it. It called
  `get_app_state`, `python_api`, `run_python` and `screenshot`; the edit was one step, "AI: Make the cube
  twice as big", and `undo` reverted it. The file wasn't touched.
- `while True: pass` with a `timeout_s` of 2 came back after 2.4 s, and the app went on.
- The mark showed "AI: Claude Code", and a click on it opened Settings > AI.
- The app quit cleanly while the server ran.

**Not checked:** Windows and Linux outside the tests; Claude Code's own question before a tool that
edits, as the try allowed the server's tools beforehand; a big import through `import_asset`.

**Security, still open:** with Full access and no token, every program on this machine can run Python as
the user, one of another user's too (§7). The setting's description says it in those words.

## 14. Phase 3 as built

| Piece | Where | Notes |
|---|---|---|
| The menu's entries | `mainMenuEntries()` (`usdcc/usd/main_menu_actions.h`) | As the user would see them: many menus are filled as they open, so they are filled first, unless the user has one open. `usdcc.app.menu_actions()` has the same |
| `list_actions` | `_mcp_tools.py` | Reads, so Read only has it. `search` narrows it down; an entry says `enabled` only when it is greyed out |
| `invoke_action` | `_mcp_tools.py`, `McpServer`'s `trigger()` | Full access. Any entry that isn't greyed out, by its path, as one undo step, "AI: Add Ground Plane". One that isn't there gets those with a similar path |
| Plugins' tools | `usdcc.mcp.tool`, `PluginManagerSidePanel` | **Tools for AI clients** under a plugin in View > Side Panels > Plugins, with "(needs Full access)" where that is so |
| Tests | `tests/mcp_server_test.cpp` | Over real HTTP |

**How an entry is triggered:** the Python tool only checks the path. The server triggers the entry after
it, with no Python around it and no call under way. An entry may open a dialog, which turns an event
loop of its own until the user has answered; inside a tool, that would hold up every other call. So:

- **The client is told of a dialog at once,** by its title, and goes on looking while the user answers:
  `get_app_state`, `screenshot` and the other reading tools work. Editing calls are refused until then.
- **What the entry does after the dialog is still the call's undo step.** An entry that goes on in the
  background, as Mesh > Triangulate does, makes a step of its own when it is done, under its own name.

**Three entries aren't for a client:** File > Exit, which would end the app before it could answer, and
Edit > Undo and Redo, as a step can't undo another; `undo` and `redo` are there for that. Nothing else is
left out: with Full access `run_python` could do it anyway, so a longer list would protect nothing.

**Not covered:** right-click menus, such as the Outliner's. `screenshot` doesn't show the system's own
dialogs, such as the one for opening a file.

**Checked in the app** (macOS, 2026-12-27, a test profile, `--mcp=full`, Claude Code 2.1.355), with the
Mesh plugin and a small one that has two tools:

- Claude Code was asked to add a quad with the plugin's tool and to triangulate it with the Mesh menu. It
  called `add_quad`, `list_actions` and `invoke_action`, and told the user that the Triangulate dialog
  waits for them. A script answered the dialog; the quad was two triangles, as one step to undo and redo.
- The Stages menu's entries were those of the open stage, though nobody had opened that menu.
- The Plugins panel listed both tools under **Tools for AI clients**.

**Not checked:** a system dialog on any platform; Windows and Linux outside the tests.
