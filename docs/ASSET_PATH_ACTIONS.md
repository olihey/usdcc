# Asset Path Actions (plan)

What a protocol plugin adds to the places usdcc shows an asset path: picking a revision of it,
approving one, moving a label, opening it in a tracker. usdcc supports several resolvers
([REMOTE_ASSETS.md](REMOTE_ASSETS.md), [PYTHON_RESOLVER.md](PYTHON_RESOLVER.md)), and the asset
server ([ASSET_SERVER.md](ASSET_SERVER.md)) brings revisions and labels that only it has. This
says how a resolver's own actions and options reach the user, from the plugin that has the
resolver, without the app knowing that resolver.

**Status:** planned 2026-12-11. Phase 1 (commands, §5) is built: §12 says what it is and where
it differs from the plan. The rest is not. "Checked" below means read in this repository on
that day; everything else is an assumption until it's built.

## 1. Decisions

- **Two parts.** What every versioned resolver has (a path pinned to a revision or a label) is a
  **capability** usdcc knows by name and builds its own UI for (§4). Everything else is a
  **command** a plugin adds to the menus of asset paths (§5).
- **Keyed by scheme,** as transports and asset sources are already
  ([transport.h](../src/cpp/assets/include/usdcc/assets/transport.h),
  [asset_sources.h](../src/cpp/usd/include/usdcc/usd/asset_sources.h)).
- **Commands are shaped like the Primvars panel's** (`id`, `label`, `applies`, `disabled`, `run`,
  [primvar_commands.h](../src/cpp/usd/include/usdcc/usd/primvar_commands.h)), from C++ and Python.
- **A menu never waits for a server.** `applies` and `disabled` look at the path and at what the
  server last said about itself, nothing else (§7).
- **A server is called through its protocol,** so its login stays in C++ and a Python command
  never holds a token (§6).
- **What changes the stage is one undo step; what changes the server is not undoable** and isn't
  in the undo history (§5.3).
- **Registered when a plugin activates,** not at the scan: unlike a resolver, nothing here has
  to exist before the first stage, so it reloads with the plugin's Python
  ([PLUGIN_DEV.md](PLUGIN_DEV.md)).

## 2. What exists today

All checked.

- **A protocol is a transport for a scheme,** registered by its plugin: `stat`, `list` and
  `listPage`, `fetch`, `put`. Python transports are planned, with the same calls
  ([PYTHON_RESOLVER.md](PYTHON_RESOLVER.md) §4).
- **Browsing is per scheme too:** `AssetSourceRegistry::forScheme()` gives the Open dialog what
  a scheme lists ([ASSET_PICKER.md](ASSET_PICKER.md) §2).
- **An endpoint has `options`,** the configuration's other keys as text, which only its protocol
  reads (S3's `region`). The Asset Servers editor shows them as a raw list.
- **Plugins can add to** the main menu, the Outliner's prim menu, the viewports' menus and the
  Primvars panel's menus ([PLUGINS.md](PLUGINS.md) §1, [PLUGIN_SDK.md](PLUGIN_SDK.md) §1).
  **Not** to any menu of an asset path.
- **Where usdcc shows an asset path, and what it offers there:**

  | Where | Its menu today |
  |---|---|
  | The asset field: an asset attribute in the Attribute Editor, a shading input in the Material Editor, Add Input's value, a reference's or payload's file ([property_editors.cpp](../src/cpp/usd/src/properties/property_editors.cpp)) | None. A browse button and Rel/Abs |
  | Layer Editor, a layer's menu (`populateLayerMenu`) | Edit target, mute, save, reload, Copy Path, Open as Stage, Show USDA |
  | Dependencies, a file's menu (`populateFileMenu`) | Select Prims Using It, Open as Stage, Show USDA, Copy Path, Re-import |
  | The Open dialog, an item's menu ([asset_picker.cpp](../src/cpp/usd/src/asset_picker.cpp)) | Add to Favourites, Copy Path |
  | The status bar's environment button ([ASSET_SOURCES.md](ASSET_SOURCES.md) §9) | Environments, Asset Servers… |
  | The Asset Browser's strip ([ASSET_BROWSER.md](ASSET_BROWSER.md) §7) | Planned |

- **`usdcc.assets` gives out no password or token** ([assets.py](../src/python/usdcc/assets.py)).
  A Python plugin can't call a server's own API with the user's login.
- **What a server answered can be forgotten** from outside the resolver only as a whole today
  (`forgetHostAnswers()`, `forgetLookups()`); [ASSET_SERVER.md](ASSET_SERVER.md) §7 needs it per
  path.

## 3. What a resolver brings

What the asset server brings, and what the others are likely to:

| What | Asset server | Other resolvers (assumptions) |
|---|---|---|
| A path pinned to one revision | `Props/Crate@12/Crate.usd` | AYON, ShotGrid: a version in the path or the query; Nucleus: `?checkpoint=`; S3: a version id |
| A name for a revision that moves | `@approved` | AYON's "hero" version; a tracker's status |
| The revisions of an item, with who, when and why | `GET /revisions/<item>` | Most |
| Actions on the server | Move a label, show history | Approve, request a review, open the task, publish |
| Per-server settings | Its library, its certificate authority | S3's region, a project id |

The first three are the same idea everywhere (§4). The fourth is a resolver's own (§5). The
last is §8.

## 4. Revisions, built by usdcc

### 4.1 What a protocol says

```cpp
namespace usdcc::assets {

struct Pin {
    std::string base;   // the path without the pin: Props/Crate/Crate.usd
    std::string pin;    // "12", "approved", or empty for the newest
};

struct Revision {
    std::string id;                  // what goes into a pin: "12"
    std::vector<std::string> labels; // the labels on it: "approved"
    double time = 0;
    std::string by, note;
};

class Versioning {
public:
    virtual ~Versioning();
    // Text only, on any thread, no network.
    virtual Pin parse(const std::string& assetPath) const = 0;
    virtual std::string withPin(const std::string& assetPath, const std::string& pin) const = 0;
    // From the server, on a worker, newest first.
    virtual Result<std::vector<Revision>> revisions(const Endpoint& endpoint, const std::string& path,
                                                    Cancel& cancel) = 0;
};

void registerVersioning(const std::string& scheme, std::shared_ptr<Versioning> versioning);
std::shared_ptr<Versioning> versioningFor(const std::string& scheme);

}  // namespace usdcc::assets
```

- **Optional, beside the transport.** A protocol without one has no revision UI, and its
  commands (§5) still work.
- **In Python** the same three calls, with `usdcc.assets.register_versioning(scheme, obj)`.
- **`parse` and `withPin` are text only,** so a menu and the asset field can call them on the
  main thread.
- **Relative paths:** `parse` gets the path as written. A relative path inside a pinned item
  (`textures/wood.png` in `Crate@12/`) has no pin of its own and isn't offered one; it follows
  its layer ([ASSET_SERVER.md](ASSET_SERVER.md) §6).

### 4.2 What usdcc builds from it

| Where | What |
|---|---|
| **The asset field** | A revision button beside Rel/Abs: **Newest**, the labels, then the revisions with who, when and the note. Its second line says what's resolved (`@approved → 12`) and **newer: 14** when there is one |
| **Layer Editor** | **Revision ▸** in a layer's menu, for a sublayer; the revision in its tooltip |
| **Dependencies** | A **Revision** column, and in the file menu **Revision ▸**, **Pin to This Revision**, **Use Newest** |
| **Composition arcs** | The same button as the asset field |
| **Open dialog, Asset Browser** | Which revision a picked item is written with: Newest by default, or a label or a revision from its strip ([ASSET_BROWSER.md](ASSET_BROWSER.md) §7) |
| **The change feed** | "A new revision of Crate. Reload?" only for paths that aren't pinned to a number ([ASSET_SERVER.md](ASSET_SERVER.md) §7) |

- **Changing a pin is rewriting the path** where it's written: the attribute's value, the arc's
  asset path, the sublayer's entry. One undo step, and Peers sends it as any edit
  ([SHARED_STAGE.md](SHARED_STAGE.md)).
- **The list of revisions is fetched when the menu opens,** shown as "Loading…" until it comes,
  and kept for the time the server's answers are (§7).
- **Pin to This Revision** writes what the path resolves to now: `@approved` becomes `@12`.

## 5. Commands

### 5.1 Adding one

```python
import usdcc.assets

def approve(ctx):
    usdcc.assets.call(ctx.resolved_path, "move_label", {"label": "approved", "revision": ctx.revision})
    ctx.forget()

def activate(plugin):
    usdcc.assets.add_path_action(
        plugin.id + ".approve", "Approve This Revision",
        run=approve,
        applies=lambda ctx: ctx.scheme == "lib" and ctx.revision,
        disabled=lambda ctx: None if ctx.can("move_labels") else "You may not move labels in this library",
        confirm="Make revision {revision} of {name} the approved one?")
```

```cpp
struct AssetPathAction {
    std::string id;             // adding one again replaces it
    QString label;              // "Review/Request..." makes a submenu
    std::function<void(const AssetPathContext&)> run;
    std::function<bool(const AssetPathContext&)> applies;                   // none: every path of its schemes
    std::function<std::optional<QString>(const AssetPathContext&)> disabled; // greyed out, with this as its tooltip
    std::vector<std::string> schemes;                                        // empty: every scheme
    QString confirm;            // asked first when set
    bool changesStage = false;  // true: run is one undo step (§5.3)
};

host.addAssetPathAction(action);  // and AssetPathActions::instance().add() elsewhere
```

- **`schemes`** is the quick filter; `applies` the rest. A command for every path, such as
  "Open in the tracker" for a studio's share, leaves `schemes` empty.
- **`label`** as the Primvars panel has it: `/` makes a submenu, `...` where it asks something.
- **The Plugins panel** lists a plugin's commands with what else it added.

### 5.2 The context

| Field | What |
|---|---|
| `asset_path` | As written: `../Crate@approved/Crate.usd` |
| `resolved_path` | What it resolves to, as `displayAssetPath()` shows it, logical |
| `scheme`, `environment`, `origin` | The scheme; the stage's environment; the endpoint that answered |
| `pin`, `revision` | From `Versioning` (§4) when the scheme has one: the pin as written, and the revision it resolves to |
| `stage` | The stage it's in; none in the Open dialog |
| `site` | Where it's written: a layer of the stack, an attribute of a prim, a reference or payload of a prim, an item of the Open dialog |
| `replace_path(new)` | Writes `new` where `site` says, as the command's undo step. Not in the Open dialog |
| `forget(paths=None)` | Forgets what the server answered for this path (or those), and refreshes what shows them (§7) |
| `can(right)` | A right the server reported (§6.2) |
| `dialog_parent` | For a command's own dialogs |

- **Several rows at once** (Dependencies, the Asset Browser) run the command once with a list of
  contexts: `run_many(contexts)` when the command has one, else `run` for each, as one undo step.

### 5.3 Undo

- **A command that changes the stage** (`changesStage`, or anything through `replace_path`) is
  one undo step, as menu actions are.
- **A command that changes the server** (approve, move a label) can't be undone from usdcc, and
  isn't put in the undo history: its `confirm` asks first, and a toast says what was done
  ([NOTIFICATIONS.md](NOTIFICATIONS.md)). Moving the label back is the command again.
- **A failure** (an exception, a refused call) is a toast with its message, and logged with the
  traceback under the plugin's source.

### 5.4 Where they appear

| Where | How |
|---|---|
| **The asset field** | A **⋯** menu: the browse button becomes a split button, Browse its default. Rel/Abs and Copy Path move into it too |
| **Layer Editor** | A layer's menu, after Copy Path |
| **Dependencies** | A file's menu, after Copy Asset Path; with several files selected, the commands every one of them has |
| **Composition arcs** | A row's menu |
| **Open dialog** | An item's menu, after Copy Path; `stage` empty, no `replace_path` |
| **Asset Browser** | The strip's buttons and its menu ([ASSET_BROWSER.md](ASSET_BROWSER.md) §7.2) |
| **The status bar's environment menu** | Commands for a server, not a path (§5.5) |

- **Built-ins first,** then a separator and the plugins' commands.
- **Grouped by plugin in a submenu** named after it once one plugin has more than three that
  apply, so a long menu doesn't grow longer for every resolver (§10 #2).

### 5.5 Commands for a server

`usdcc.assets.add_server_action(id, label, run, applies=None)`, with a context of the environment
and its endpoints: "Open the server's web page", "Manage labels…". In the status bar's
environment menu and the Asset Servers editor's row menu.

## 6. Calling the server

### 6.1 Through the protocol

A command needs the server's own API (`PUT /labels/...`), with the user's login. `usdcc.assets`
gives out no token, by design. So the protocol makes the call:

```cpp
class Transport {
    ...
    // A named operation of this protocol, with JSON in and out (phase 2). "Not supported"
    // unless overridden.
    virtual Result<std::string> call(const Endpoint& endpoint, const std::string& path,
                                     const std::string& operation, const std::string& json, Cancel& cancel);
    virtual std::vector<std::string> operations() const { return {}; }
};
```

```python
usdcc.assets.call("lib://show/Props/Crate@12/", "move_label", {"label": "approved"})
```

- **Credentials stay in C++,** in the protocol, as for every fetch and save.
- **A Python transport implements it too,** for a resolver whose protocol is in Python.
- **`call` resolves the path to its endpoint** as `stat` does, with the stage's environment or
  the one given.
- **The same operations are there for scripts,** in the app and in a plain Python, and for an
  MCP tool later ([MCP.md](MCP.md)).
- **It waits with the GIL released,** as the rest of `usdcc.assets` does. A command that calls it
  runs on a worker (§7).

### 6.2 What the user may do

- **A protocol says, per endpoint, what the user may do,** from what the server reported:
  `Transport::rights(endpoint) -> set<string>`, kept with the endpoint's other answers.
- **The asset server** reports them in `GET /api/v1`, which already says what it can do
  ([ASSET_SERVER.md](ASSET_SERVER.md) §5): this adds the user's own rights there (read, write,
  edit metadata, move labels, administer, §12).
- **`ctx.can()` reads only what's kept.** Unknown yet: the command is shown greyed out with
  "Asking the server…", and the menu is refreshed when the answer comes.

## 7. Threads and waiting

- **`applies`, `disabled`, `parse`, `withPin`** run on the main thread while a menu is built. No
  network, no file reads.
- **What needs the server** (revisions, rights) is asked on a worker as the panels' resolving is
  ([REMOTE_ASSETS.md](REMOTE_ASSETS.md) §10, `NoWait`), and fills the menu when it comes.
- **`run` is on the main thread.** A command that calls the server uses
  `usdcc.assets.in_background(fn, done)`, which shows the panel busy
  ([PANEL_BUSY.md](PANEL_BUSY.md)) and calls `done` on the main thread. A command that blocks
  freezes the app, as any menu action does.
- **`forget()` per path** is new in `usdcc_assets`: the resolver's answers and the lookups for
  those paths, then `AssetAnswers::changed`, which refreshes the panels. A moved label resolves
  to its new revision at the next resolve; open layers on it are offered a reload as the change
  feed does.

## 8. Per-server settings

- **A protocol describes its endpoint options:** `Transport::optionFields()`, each with a key, a
  label, a type (text, number, choice, flag), a default and a tip.
- **The Asset Servers editor** shows them as fields under the URL, and keeps the raw list for
  keys no field names.
- **S3's** `region` and `bucketInHost` ([S3_RESOLVER.md](S3_RESOLVER.md) §6) are the first.
- **Small and separate:** nothing in §4 to §7 needs it.

## 9. Phases

| Phase | Work | Tests |
|---|---|---|
| **1. Commands** | `AssetPathActions`, the context with `site` and `replace_path`, `Host::addAssetPathAction`, `usdcc.assets.add_path_action`; the asset field's ⋯ menu; Layer Editor, Dependencies, arcs, Open dialog; the Plugins panel's listing | A command on one scheme only; greyed with its reason; `replace_path` undone in one step; a command raising, toasted; a plugin reloaded, its commands replaced |
| **2. Calling the server** | `Transport::call`, `operations`, `rights`; `usdcc.assets.call`, `in_background`; `forget()` per path | A call with a login, from Python, no token seen; a refused call; rights unknown then known, the menu refreshed |
| **3. Revisions** | `Versioning`, its Python side; the revision button, the column, Pin to This Revision, Use Newest; the Open dialog's choice | A pin changed and undone; `@approved` pinned to its number; a relative path in a pinned item offered nothing; a slow server leaves the menu usable |
| **4. With the asset server** | Its protocol plugin's `Versioning`, `call` (`move_label`, `history`) and commands: Approve, Move Label…, Show History…, Copy Link to This Revision | Against the real server ([ASSET_SERVER.md](ASSET_SERVER.md) §14) |
| **5. Settings and servers** | `optionFields`; server commands | S3's options as fields; a raw key kept |

Phase 1 needs no server, and is useful to a studio's own share (open in the tracker, copy a
link). Phase 4 follows the asset server's phase 3 (revisions).

## 10. Open questions

1. **A pin outside the path.** Some resolvers pick a version from the resolver context rather
   than the path (a pinning file for a whole stage). `Versioning` would then work on the
   context, or such a resolver has commands only. Decide when one is supported.
2. **Inline or a submenu per plugin** (§5.4): more than three is a guess, to be tried with two
   real plugins.
3. **Commands in the Outliner's prim menu** for the prim's references and payloads ("Crate:
   Approve…"), or only where the path itself is shown?
4. **Several rows at once** (§5.2): one call with all contexts, or one per row?
   `run_many` lets a plugin choose; whether that's worth the second call is open.
5. **Pinning a whole stage:** "Pin everything to what's resolved now" across Dependencies, as a
   built-in command. Useful for a render; how it handles a relative path in an item is §4.1's
   rule.
6. **Names:** `Versioning` and `Pin` beside the asset server's "revision" and "label".

## 11. Not planned

- **Commands that run before the window,** or from a plugin's manifest without its code: menus
  exist only once plugins are active.
- **A UI a protocol draws itself** inside the asset field. It gets a menu and the revision
  button; a dialog of its own is its command's.
- **Undo of a server's change** (§5.3).
- **Tokens for Python** (§6.1).

## 12. Phase 1, as built

Commands on asset paths, with no server called
([asset_path_actions.h](../src/cpp/usd/include/usdcc/usd/asset_path_actions.h)).

- **The registry** is `AssetPathActions`, in `usdcc_usd_ui`: `add` (one with the same id
  replaces it), `remove`, `find`, `applicable(context)`. `addAssetPathActions(menu, context)`
  adds the ones that apply after a separator, and `runAssetPathAction()` runs one as its menu
  entry does: its `confirm` question, then `run`, as one undo step where the place has one.
  A menu entry runs it queued, once the menu is gone, so a command that rebuilds the panel
  doesn't delete the menu under itself.
- **The scheme** is the URI's, lowercase (`webdav`, `s3`, `https`), and `file` for anything
  that isn't a URI: a path on disk, a relative one, one inside a `.usdz`. A local file is a
  scheme too, so a studio's "open in the tracker" can be limited to it.
- **From C++:** `Host::addAssetPathAction(AssetPathAction)`. The id is made the plugin's own
  (`<plugin id>.<id>`), and its owner the plugin, which the Plugins panel lists as "Asset
  path action". `kHostVersion` stays 1: Host's layout is unchanged.
- **From Python:** `usdcc.assets.add_path_action(id, label, run, applies=None, disabled=None,
  schemes=None, confirm="")` and `remove_path_action(id)`. `run`, `applies` and `disabled`
  get a `PathContext`: `asset_path`, `resolved_path`, `scheme`, `environment`, `origin`,
  `name`, `stage`, `site` (`kind`, `layer`, `layers`, `prim`, `property`), `can_replace` and
  `replace_path(path)`. `pin` and `revision` are there, empty until phase 3. Registered in
  `activate()`, a command is taken back when the plugin reloads. An exception in `run` is
  logged with its traceback under the plugin's logger, and is a toast.
- **The site** says where the path is written, and `replace_path()` rewrites it there:

  | Where | Site | What `replace_path()` writes, and the undo step |
  |---|---|---|
  | The asset field (Attribute Editor, Material Editor, Add Input) | `attribute`: the prim and the attribute | The field's value, as if typed: the field's own edit step |
  | Layer Editor, a sublayer | `sublayer`: its parent | The entry of the parent's sublayer list; its offset stays. Not when it, or a layer under it, has unsaved edits or is the edit target: the old layer is dropped once nothing names it |
  | Layer Editor, the root or session layer | `none` | Nothing |
  | Dependencies, a file | `dependency`: every layer that names it | Every sublayer, reference, payload and asset value in those layers that names the same file (`UsdUtilsModifyAssetPaths`); nothing when one of them is inside a referenced file |
  | Composition section, a reference or payload | `reference`, `payload`: the prim, its layer | That one entry, by its part of the list op, prim and offset (never a `delete` of the same file), where the arc is the edit target's; nothing for one from another layer or inside a referenced file |
  | Open dialog, an item | `item`: no stage | Nothing |

  The step records the layers it writes and the edit target, so a command that also edits
  the stage the usual way is one step with it. `replace_path()` inside `run` joins the
  command's step; called later (from a callback) it is a step of its own, "Replace
  Crate.usd". `canRewriteIn()` gives no `replace_path()` for a layer that can't be edited, one
  outside the stage's own layer stack (inside a referenced file: a library's), and, while the
  stage is shared, any layer but the live one, which is all Peers syncs (SHARED_STAGE.md §2;
  §4.2's "Peers sends it as any edit" holds for the asset field only). Writing an override
  into the live layer instead is for when a command needs it.
- **A failure** (an exception, or `run` refusing) undoes what the command wrote, leaves no
  step, and is an error toast named after the command, logged under the plugin
  (`plugin:<id>`, category `usdcc.assets.actions`).
- **A plugin's submenu:** more than three of one plugin's commands that apply to one path go
  into a submenu named after the plugin (§10 #2, still to be tried with two real plugins).

Where it differs from the plan:

- **The asset field keeps Rel/Abs as its own button.** The browse button is a split button:
  Browse, its default, and a menu of Browse..., Copy Path, Copy Resolved Path and the
  commands. Phase 3's revision button goes beside Rel/Abs, as the issue has it.
- **Several rows at once** (§5.2): `addAssetPathActions()` takes several contexts and offers
  what every one of them has, each run once per context in one step. No `run_many` yet, and
  Dependencies selects one file at a time, so nothing uses it yet (§10 #4).
- **Not yet:** `can()`, `forget()` and `call()` (phase 2), the Asset Browser (not built), and
  commands for a whole server (§5.5, phase 5).

