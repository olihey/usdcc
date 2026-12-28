# Asset Path Actions (plan)

What a protocol plugin adds to the places usdcc shows an asset path: picking a revision of it,
approving one, moving a label, opening it in a tracker. usdcc supports several resolvers
([REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md), [PYTHON_RESOLVER.md](../planned/PYTHON_RESOLVER.md)), and the asset
server ([ASSET_SERVER.md](../in-progress/ASSET_SERVER.md)) brings revisions and labels that only it has. This
says how a resolver's own actions and options reach the user, from the plugin that has the
resolver, without the app knowing that resolver.

**Status:** planned 2026-12-11. Phase 1 (commands in every menu of a path, §5.7), phase 2
(calling the server, §7.1), phase 3 (revisions, §4.3), phase 4 (with the asset server, §4.4)
and phase 5 (server commands, §5.8, and per-server settings, §8.1) are built. "Checked" below
means read in this repository on that day; everything else is an assumption until it's built.

## 1. Decisions

- **Two parts.** What every versioned resolver has (a path pinned to a revision or a label) is a
  **capability** usdcc knows by name and builds its own UI for (§4). Everything else is a
  **command** a plugin adds to the menus of asset paths (§5).
- **Keyed by scheme,** as transports and asset sources are already
  ([transport.h](../../src/cpp/assets/include/usdcc/assets/transport.h),
  [asset_sources.h](../../src/cpp/usd/include/usdcc/usd/asset_sources.h)).
- **Commands are shaped like the Primvars panel's** (`id`, `label`, `applies`, `disabled`, `run`,
  [primvar_commands.h](../../src/cpp/usd/include/usdcc/usd/primvar_commands.h)), from C++ and Python.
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
  ([PYTHON_RESOLVER.md](../planned/PYTHON_RESOLVER.md) §4).
- **Browsing is per scheme too:** `AssetSourceRegistry::forScheme()` gives the Open dialog what
  a scheme lists ([ASSET_PICKER.md](../in-progress/ASSET_PICKER.md) §2).
- **An endpoint has `options`,** the configuration's other keys as text, which only its protocol
  reads (S3's `region`). The Asset Servers editor shows them as a raw list.
- **Plugins can add to** the main menu, the Outliner's prim menu, the viewports' menus and the
  Primvars panel's menus ([PLUGINS.md](PLUGINS.md) §1, [PLUGIN_SDK.md](../PLUGIN_SDK.md) §1).
  **Not** to any menu of an asset path.
- **Where usdcc shows an asset path, and what it offers there:**

  | Where | Its menu today |
  |---|---|
  | The asset field: an asset attribute in the Attribute Editor, a shading input in the Material Editor, Add Input's value, a reference's or payload's file ([property_editors.cpp](../../src/cpp/usd/src/properties/property_editors.cpp)) | None. A browse button and Rel/Abs |
  | Layer Editor, a layer's menu (`populateLayerMenu`) | Edit target, mute, save, reload, Copy Path, Open as Stage, Show USDA |
  | Dependencies, a file's menu (`populateFileMenu`) | Select Prims Using It, Open as Stage, Show USDA, Copy Path, Re-import |
  | The Open dialog, an item's menu ([asset_picker.cpp](../../src/cpp/usd/src/asset_picker.cpp)) | Add to Favourites, Copy Path |
  | The status bar's environment button ([ASSET_SOURCES.md](../in-progress/ASSET_SOURCES.md) §9) | Environments, Asset Servers… |
  | The Asset Browser's strip ([ASSET_BROWSER.md](../in-progress/ASSET_BROWSER.md) §7) | Planned |

- **`usdcc.assets` gives out no password or token** ([assets.py](../../src/python/usdcc/assets.py)).
  A Python plugin can't call a server's own API with the user's login.
- **What a server answered can be forgotten** from outside the resolver only as a whole today
  (`forgetHostAnswers()`, `forgetLookups()`); [ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §7 needs it per
  path.

## 3. What a resolver brings

What the asset server brings, and what the others are likely to:

| What | Asset server | Other resolvers (assumptions) |
|---|---|---|
| A path pinned to one revision | `Props/Crate/Crate.usd@12` | AYON, ShotGrid: a version in the path or the query; Nucleus: `?checkpoint=`; S3: a version id |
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
    // The labels the server has for its revisions, in its order (REVISION_LABELS.md §4.1).
    // Not supported unless overridden: a protocol whose labels are any name.
    virtual Result<std::vector<LabelKind>> labels(const Endpoint& endpoint, Cancel& cancel);
};

void registerVersioning(const std::string& scheme, std::shared_ptr<Versioning> versioning);
std::shared_ptr<Versioning> versioningFor(const std::string& scheme);

}  // namespace usdcc::assets
```

- **Optional, beside the transport.** A protocol without one has no revision UI, and its
  commands (§5) still work.
- **In Python** the same three calls, with `usdcc.assets.register_versioning(scheme, obj)`, and
  `labels(server)` for one with a list of labels.
- **A list of labels** (`LabelKind`: name, description, unique, the right it needs, color,
  retired) is what the Label menu is made from ([REVISION_LABELS.md](REVISION_LABELS.md) §4.2);
  kept as revisions are, by server.
- **`parse` and `withPin` are text only,** so a menu and the asset field can call them on the
  main thread.
- **An `@` in a path** (the asset server's `Crate.usd@12`) ends USDA's `@…@` quoting. OpenUSD
  writes such a path as `@@@./Crate.usd@12@@@` and reads it back unchanged, in sublayers,
  references and values (checked on 26.11); USDA written by hand, and tests, must quote it so.
- **Relative paths:** `parse` gets the path as written. A relative path without a pin of its
  own (`textures/wood.png` in `Crate.usd@12`) isn't offered one, and gets the newest
  ([ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §6).

### 4.2 What usdcc builds from it

| Where | What |
|---|---|
| **The asset field** | A revision button beside Rel/Abs: **Newest**, the labels, then the revisions with who, when and the note. Its second line says what's resolved (`@approved → 12`) and **newer: 14** when there is one |
| **Layer Editor** | **Revision ▸** in a layer's menu, for a sublayer; the revision in its tooltip |
| **Dependencies** | A **Revision** column, and in the file menu **Revision ▸**, **Pin to This Revision**, **Use Newest** |
| **Composition arcs** | The same button as the asset field |
| **Open dialog, Asset Browser** | Which revision a picked item is written with: Newest by default, or a label or a revision from its strip ([ASSET_BROWSER.md](../in-progress/ASSET_BROWSER.md) §7) |
| **The change feed** | "A new revision of Crate. Reload?" only for paths that aren't pinned to a number ([ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §7) |

- **Changing a pin is rewriting the path** where it's written: the attribute's value, the arc's
  asset path, the sublayer's entry. One undo step, and Peers sends it as any edit
  ([SHARED_STAGE.md](SHARED_STAGE.md)).
- **The list of revisions is fetched when the menu opens,** shown as "Loading…" until it comes,
  and kept for the time the server's answers are (§7).
- **Pin to This Revision** writes what the path resolves to now: `@approved` becomes `@12`.

### 4.3 Revisions as built

*Built 2026-12-12, phase 3. The asset server's protocol has one since phase 4 (§4.4).*

- **[versioning.h](../../src/cpp/assets/include/usdcc/assets/versioning.h), in `usdcc_assets`:**
  - `Pin`, `Revision` and `Versioning` as in §4.1. `revisions()` returns `Result<Revisions>`.
  - `registerVersioning(scheme, v)`. Null takes it away and forgets every list.
  - `versioningFor(scheme)`, and `versioningOf(path)`, which gives none for a relative path.
  - `knownRevisions()` never waits, as `knownRights()` doesn't (§7.1). A list is kept 10
    minutes, a failure 30 seconds, by endpoint and the path without its pin. So `@approved` and
    `@12` share one list.
  - `forgetRevisionsOf()` runs on `forgetUris()`; `forgetLookups()` forgets them all.
  - **A scheme with no server in the configuration** (a Python resolver's) is asked with an
    empty endpoint, and the path is the whole URI.
  - `parseFilePin()`/`withFilePin()`: the asset server's pin after the file's name
    (`chars/hero.usda@12`), only on a name with an extension ([FILE_REVISIONS.md](FILE_REVISIONS.md)).
    It was a pin on the folder until 2026-12-14.
  - `revisionFor(revisions, pin)`: the revision a pin names, by id then label; the newest for
    no pin.
- **The context:** `versioning()`, `pin()`, `withPin(pin)` and `revisions()`. `revisions()`
  throws `AskingServer` until the server has said, and the server's message when it couldn't
  list them. A relative path gets revisions only when it's pinned itself (`../props/crate.usda@12`).
- **In every menu of one path** (the app's block, §5.7): **Revision ▸**, **Pin to This
  Revision** and **Use Newest**, greyed out with their reason. Not in the Open dialog, which
  has a choice of its own, and no Revision ▸ for several Dependencies rows. The submenu shows
  "Loading…" until the list comes, then fills while it's open. Each pick is one undo step,
  named "Pin to Revision 12", "Pin to approved" or "Use Newest".
- **The asset field:** a button between Rel/Abs and Browse with the pin on it (`@approved`,
  Newest), its menu the same list. A pick is the field's own edit, so Add Input's field has it
  too, and so has a composition arc's file row, which is the same field. The second line puts
  `revisionSummary()` before the server: `@approved → 12 · newer: 14`.
- **Dependencies:** a Revision column, hidden while no file has revisions.
- **Layer Editor:** a sublayer's tooltip says "Revision: …"; its menu has the commands above.
- **Open dialog:** "Revision:" beside Relative/Absolute, for one chosen file whose path has
  revisions. It offers Newest, the labels and the revisions, and starts at the pin the path has.
  The file is written with the one chosen.
- **Python:** `usdcc.assets.register_versioning(scheme, obj)`, where `obj` has `parse`,
  `with_pin` and `revisions(path, server)`, returning `Revision`s or dicts. The Plugins panel
  lists it, and a reload takes it away. Also `parse_pin`, `with_pin`,
  `revisions(path, environment=None, origin=None)` (it waits), `parse_file_pin` and
  `with_file_pin`.
- **Decided while building:**
  - The revision commands are part of the app's block, not a plugin's, so every menu of a path
    has them in the same place.
  - An `@` in a path must be written `@@@…@@@` in USDA (§4.1). The tests found it.
- **Not built yet:** the Asset Browser's strip, and the change feed's "a new revision" (both
  wait for the asset server).
- **Tests:**
  - **Pass on Linux:** `assets_file_pins` (was `assets_folder_pins`) and `assets_revisions_are_asked_once_without_waiting`
    (fake protocol, against the real `usdcc_assets`); `asset_path_actions_revisions`; the Python
    side through the bindings in a harness module.
  - **Also passed here,** in a build of the menu, field and picker sources alone:
    `asset_path_menu_revisions` (a slow server, the menu usable meanwhile; `@approved` pinned to
    12 and undone; a relative path offered nothing), `asset_path_menu_asset_field_revision` and
    `asset_picker_revision_choice`.
  - **Only compiled for syntax here, not run:** `python_assets_revisions` in
    `usdcc_python_tests`.

### 4.4 With the asset server, as built

*Built 2026-12-12, phase 4, on the asset server's revisions
([ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §6); per file since 2026-12-14
([FILE_REVISIONS.md](FILE_REVISIONS.md)).*

- **Its `Versioning`,** in [assetserver_protocol.cpp](../../src/plugins/assetserver/src/assetserver_protocol.cpp):
  - **The pin is after the file's name,** as the server reads it: `Crate.usd@12`,
    `Crate.usd@approved`, by `parseFilePin()`. Text only: a file's path is its own key, so
    nothing is learned from the server. A label is a lowercase letter, then letters, digits, `_`
    and `-`.
  - **`revisions()`** asks `GET revisions/<file>`, without the pin; a file with nothing there
    has none.
- **The extension of a pinned file** is its name's: `CachingResolver::_GetExtension()` takes the
  pin off for a scheme with versioning, so Sdf and Hio choose the format of `Crate.usd@12` as
  `usd`, and the disk cache's copy keeps `.usd`. A pinned path is looked up with a stat of its
  own, not in its folder's listing, which has only the newest.
- **Its `call()`:** `history`, `publish` (`{"note"}`, or on a folder `{"note", "files"}`),
  `put_label` (`{"label", "revision"}`; `move_label` is its older name) and `remove_label`
  (`{"label"}`, with `"revision"` off that one only), on the file the path names without its
  pin; `labels` and `set_labels` (`{"labels", "etag"}`) for the library's list. The server's
  answer comes back as it is.
- **Its `labels()`:** `GET labels`, the library's list; from a server older than the list,
  `approved`, unique.
- **Its `rights()`:** `GET /api/v1`'s rights for the endpoint's library: `read`, `write`,
  `labels`, `meta`; `admin` is all of them.
- **The commands are the app's,** in the block every menu of a path has (§5.7), for any protocol
  whose `operations()` has the call they make, and not a plugin's: a protocol is a resolver
  library with no Qt and no `Host`, and the dialogs they need are the app's. Each is greyed out
  with why, and a call goes on a worker (`core::runOnWorker`); its failure is a toast in the
  server's words, and on success the path's answers are forgotten (§7) so the panels ask again.
  - **Publish...** (`publish`, the right `write`): a note, then the file as it is now becomes
    its next revision, unless it hasn't changed. With several Dependencies rows, one note for
    all of them, a call each, and one toast for what came of it. From the Open dialog too.
  - **Label ▸** (`put_label` and `remove_label`; [REVISION_LABELS.md](REVISION_LABELS.md)
    §4.2): the labels of the server's list, the ones the path's revision has checked. Picking
    one puts it on or takes it off, after a question that says what paths pinned to it read
    from then on; one the user hasn't the right for is greyed with why. For several files of
    one server too, a call each, and in the menu of a row of Show History..., for that revision.
  - **Approve This Revision** and **Move Label...** (`move_label`, the right `labels`) are what a
    protocol has instead whose labels are any name: one with `move_label` and no `put_label`.
    `approved` on the revision the path is pinned to; and a label, one there is or a new name,
    with the revision to put it on.
  - **Show History...** and **Copy Link to This Revision**, for any protocol with versioning:
    the revisions in a window of their own, the path's in bold; the path absolute and pinned to
    the number its pin names now.
- **Manage Labels...** is among a server's commands (§5.5), the app's own and not in the
  plugins' registry: the library's list in a dialog, for an administrator to add to, retire
  from and put in order.
- **Not built yet:** the other paths pinned to a label that moved are seen to move at their next
  resolve, not at once.
- **Tests:**
  - **Pass here:** `assets_assetserver_revisions_publish_pin_and_label` (the fake asset server of
    the test program, which has revisions now; 30 checks), `asset_path_menu_server_revisions`
    (the five commands on a server with those operations, dialogs answered; 20 checks), and
    the server's `test_api_revisions.py`.
  - **Against the real server:** `assets_assetserver_revisions_on_a_real_server`, when
    `USDCC_ASSETSERVER_E2E` is set: publish, save, publish again, read revision 1 and open a
    stage at it, a label put on it and read, a revision that isn't there, a revision not saved
    over. Rewritten for files on 2026-12-14 and not run here since: the Linux job of
    `build.yml` runs it.

## 5. Commands

### 5.1 Adding one

```python
import usdcc.assets

def approve(ctx):
    usdcc.assets.call(ctx.resolved_path, "put_label", {"label": "approved", "revision": ctx.revision})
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
| `asset_path` | As written: `../Crate/Crate.usd@approved` |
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
  contexts: `run_many(contexts)` when the command has one, else `run` for each, as one undo step
  (*built*, §5.7).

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
| **The asset field** | A **⋮** button after Browse, its menu Browse..., then the block (*built*, §5.7). Browse and Rel/Abs stay buttons: a split button would be the app's first, and Rel/Abs is used often |
| **Layer Editor** | A layer's menu: Copy Identifier, then the block (*built*, §5.7) |
| **Dependencies** | A file's menu: Select Prims Using It, Re-import, Load/Unload Everywhere, then the block (*built*, §5.7, one file); with several files selected, the commands every one of them has |
| **Composition arcs** | The Outliner's Composition submenu: a reference's or payload's entry, its details, then the block (*built*, §5.7); in the Attribute Editor, the arc row's actions button (Remove, Re-import, then the block), its file field without a ⋮ of its own |
| **The USDA view** | A file link's menu: Open Here, Open in New Panel, then the block (*built*, §5.7) |
| **Open dialog** | A file's menu: the block, without Open as Stage (*built*, §5.7); `stage` empty, no `replace_path` |
| **Asset Browser** | The strip's buttons and its menu ([ASSET_BROWSER.md](../in-progress/ASSET_BROWSER.md) §7.2) |
| **The status bar's environment menu** | Commands for a server, not a path (§5.5; *built*, §5.8) |
| **The Asset Servers editor** | A server's row menu: Test, then commands for that server (*built*, §5.8) |

- **One block, the same everywhere** (*built*, §5.7): after the menu's own entries and a
  separator, the app's commands in a fixed order (Open as Stage, Show USDA, Show Prims, Show in
  the file manager, Copy Path, Copy Resolved Path; then, for a path with revisions, Revision ▸,
  Pin to This Revision and Use Newest, §4.3), then a separator and the plugins' commands.
  An entry that can't be used is greyed with the reason, not left out, so the block keeps its
  shape; only Copy Resolved Path (when there is nothing else to copy), Open as Stage (in the
  Open dialog) and the revision commands (for a path without revisions, and in the Open dialog)
  are left out.
- **Grouped by plugin in a submenu** named after it once one plugin has more than three that
  apply, so a long menu doesn't grow longer for every resolver (§10 #2).

### 5.5 Commands for a server

`usdcc.assets.add_server_action(id, label, run, applies=None)`, with a context of the environment
and its endpoints: "Open the server's web page", "Manage labels…". In the status bar's
environment menu and the Asset Servers editor's row menu (*built*, §5.8).

### 5.6 Rewriting a path where it's written

*Tried 2026-12-11 on OpenUSD 26.11 (its Python package); built in `usdcc_usd`
([asset_path_sites.h](../../src/cpp/usd/include/usdcc/usd/asset_path_sites.h)), with tests in
`asset_path_sites_*` in `usdcc_tests`. The tests pass, also under AddressSanitizer and
UndefinedBehaviorSanitizer, compiled on Linux against OpenUSD's core alone at the commit
`deps/usd.json` pins; not yet in a full build of the app. Not yet behind a command: the
context's `replace_path` (§5.2) is the next step.*

`replace_path` and every pin (§4.2) rewrite a path that's already written. A **site** is one place
one path is written: a layer's sublayer entry; a prim spec's references or payloads, also a
variant's (`/V{v=x}`); an asset or `asset[]` attribute, with its default, its time samples and
its elements together.

**Written where it's written, not overridden from the edit target.** Tried both:

| Where the path is | Overridden from the edit target | Rewritten in place |
|---|---|---|
| A reference in a weaker layer of the stage | Works, but **moves it first** in the list: `b, a, c` composed as `a12, b, c`, which changes whose opinions win | Same place, same part (`prepend`), prim path and offset kept |
| A reference inside a referenced file | **Doesn't replace it:** that file's arcs compose in its own layer stack, so the override is added beside it and both compose | Would change a file other stages use |
| A sublayer entry | Not possible | Kept, but OpenUSD **drops its offset** when the path is set (10 became 0), so it's put back |
| An attribute's value | Works, as typing in the field does | Works; the samples naming it change too |

- **So a site is rewritten in its own layer,** which may not be the edit target. The command says
  which layer it changes, and the step records it (`UndoManager::applyAcrossLayers` over
  `siteLayers()`).
- **Only the stage's own layers:** its root layer stack and session layer. A site in a file the
  stage references or loads is refused, with "Written in Crate.usd, which this stage references
  or loads… Open Crate.usd as a stage to change it." So are a muted layer, one that can't be
  edited, and a site that no longer has the path.
- **This differs from the Attribute Editor,** which edits only arcs written in the edit target
  ([COMPOSITION_ARCS.md](COMPOSITION_ARCS.md) §4). Typing a path changes the user's opinion
  there; a pin changes the reference itself, wherever it is.
- **One file named in several places** (a Dependencies row) is several sites, each rewritten with
  its own spelling (`./a.usda` and `../x/a.usda` each get their pin), in one step. A refused
  site is listed and the others are written; a command that wants all or none asks
  `whyNotRewritable()` first.
- **An entry that becomes one already in its list is merged** by OpenUSD (`ModifyOperations`):
  pinning `@./a.usda@` where `@./a@12.usda@` is already referenced leaves one.
- **Not covered:** value clips' asset paths, and asset paths in metadata or dictionaries
  (`assetInfo`, custom data). `UsdUtilsModifyAssetPaths` reaches those, but it rewrites a whole
  layer, not one site.

### 5.7 The registry as built

*Built 2026-12-11, phase 1's registry and context; no panel uses it yet.*

- **[asset_path_actions.h](../../src/cpp/usd/include/usdcc/usd/asset_path_actions.h), in
  `usdcc_usd`, without Qt:** `AssetPathActions` (add, replace in place, remove, find,
  `applicable()`), `AssetPathAction`, `AssetPathContext`, `runAssetPathAction()`,
  `confirmationText()` and `assetPathScheme()`.
  - **Why not Qt, as the Primvars panel's commands are:** Python's `usdcc.assets` works in a
    plain interpreter too ([REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §10), and a script should see
    the same commands; labels and reasons are UTF-8 strings.
  - **Schemes** are compared lowercased; `""` stands for a local file, and a relative path takes
    the scheme of what it resolves to (`tex/a.png` in a WebDAV layer is `webdav`).
  - **A command whose `applies` or `disabled` throws** is left out of the menu rather than
    breaking it. One that throws when it runs comes back as an error, which the menu shows in a
    toast.
- **The contexts of the places:** `arcPathContext()`, `attributePathContext()` (the strongest
  spec that writes the value), `layerPathContext()` (the entry in its parent's sublayer list, as the
  Layer Editor lists it), `filePathContext()` (a Dependencies row: the sites in its layers that the panel's own
  test says name the file) and `pickedPathContext()`. The environment is the caller's
  (`stageAssetEnvironment()`), so the registry needs nothing of `usdcc_assets`.
- **`replacePath()` and `rewrite()`** go through the context's `rewriter`;
  [asset_path_menu.h](../../src/cpp/usd/include/usdcc/usd/asset_path_menu.h)'s
  `bindAssetPathUndo()` makes it one step of `UndoManager::applyAcrossLayers` over the sites'
  layers. Without one (a test, a plain Python) the sites are written directly.
- **`addAssetPathActions(menu, context)`** in `usdcc_usd_ui`: after a separator, submenus for
  `/`, greyed with the reason as the tooltip, the command found again when it's triggered (a
  plugin may have gone), the question asked first.
- **Tests:** `asset_path_actions_*` in `usdcc_tests` pass on Linux against OpenUSD's core, also
  under the sanitizers. `asset_path_menu_*` in `usdcc_ui_tests` (the menu, and a pin undone and
  redone in a weaker sublayer) are only compiled for syntax here, against Qt 6.4: not run.
- **The asset field** has it (2026-12-11): a **⋮** button after Browse, a square icon button
  whose menu pops up at once, as the Layer Editor's Add does. `EditorHints::assetPathContext`
  makes the context each time the menu opens; the Attribute Editor (and the Material Editor,
  the same sheet) sets it for an asset attribute that has a value, at the stage's time, and for
  a reference's or payload's file. A reference's or payload's field has no ⋮ of its own: the
  arc row's actions button has the block (`EditorHints::assetMoreButton`). Add Input's field,
  which writes nothing yet, has the built-in entries only. A rewrite is one undo step on the
  sheet's stage. Test: `asset_path_menu_asset_field`, compiled here, not run.
- **The Layer Editor** has it (2026-12-11): a layer's menu ends with the path's commands, after
  Show Prims. The context is built from the tree's own entry (its parent and the path as the
  parent writes it, `LayerEntry::authoredPath`) rather than by resolving the parent's sublayer
  paths again: a missing sublayer, or a muted one that isn't open, has no layer to resolve to
  but can still be pointed elsewhere. The root and session layers are written nowhere; their
  commands show, with no site, so `whyNotRewritable()` says why a rewrite can't be done.
  In-memory layers get the app's block only (see the block, below).
  A rewrite is one undo step on the parent. **Edge:** a muted sublayer rewritten to another path
  comes back unmuted, since muting is by identifier; undo brings the old path back muted. Test:
  `asset_path_menu_layer_editor`, compiled here, not run.
- **Dependencies** has it (2026-12-11): a file's menu ends with the file's commands.
  `dependencyPathContext()` (in [dependencies.h](../../src/cpp/usd/include/usdcc/usd/dependencies.h),
  next to the code that groups the files) takes the sites in the row's layers that point at the
  row's file, as `stageDependencies()` decided it, so `./a.usd` and an absolute spelling are both
  rewritten, each in its own spelling, in one undo step. Only kinds the row counts are taken:
  with Show Asset Attributes off, an attribute naming the same file is left alone. A file
  written only inside a referenced file (a nested reference) has its sites, each refused with
  the reason. `filePathContext()`'s test now gets the whole site, not only its path. Tests:
  `dependency_path_context` in `usdcc_tests` passes here, against stand-ins for the server
  lookups (local files only); `dependencies_panel_path_commands` is compiled, not run.
  Several rows at once: see `run_many`, below.
- **The Open dialog** has it (2026-12-11): a file's menu in the list ends with its commands. The context is `pickedPathContext()`: the item's path (a file on disk or a
  server's logical path), the server that listed it (the list's Server column) and the
  dialog's environment; no stage and no site, so `whyNotRewritable()` says why nothing can be
  rewritten. A command that needs to write must check that first. Folders get none: the
  commands are for a file's path. `populateEntryMenu()` builds the menu, for tests. Test:
  `asset_picker_item_menu_commands`, on the fake source, compiled here, not run.
- **Composition arcs** have it (2026-12-11) in both places: the Attribute Editor's arc file
  field (the asset field, above) and the Outliner's Composition submenu, where a reference's or
  payload's entry ends with the file's commands after its details. Both use
  `arcPathContext()`, the arc's entry in its list op as the site; an arc from inside a
  referenced file is refused with the reason, and an internal reference names no file and gets
  none. A rewrite is one undo step on the menu's stage. Test:
  `prim_context_menu_arc_path_commands`, compiled here, not run.
- **Plugins can add commands** (2026-12-11).
  - **C++:** `Host::addAssetPathAction(action)` takes a whole `AssetPathAction`; its id becomes
    `<plugin id>.<id>` (or `.<label>` without one), and the Plugins panel lists it. The test
    plugin adds one for `webdav://` and removes it when deactivated.
  - **Python:** `usdcc.assets.add_path_action(id, label, run, applies=None, disabled=None,
    schemes=(), confirm="")`, `remove_path_action(id)`, `path_actions()`. Taken back when the
    plugin reloads, and noted for the Plugins panel, as `usdcc.primvars.add_menu_action()` is.
    The binding (`bind_asset_path_actions.cpp`) is in the shared bindings, so a plain Python has
    the same registry; for a script of its own there are `path_context(path)`,
    `attribute_path_context(stage, attribute, time=None)`, `applicable_path_actions(context)`
    and `run_path_action(id, context)`.
  - **The Python context** has `place`, `asset_path`, `resolved_path`, `scheme`, `origin`,
    `environment`, `name`, `stage` (OpenUSD's own `Usd.Stage`, or None), `sites` (tuples, as
    the plan's `site` became a list once a Dependencies row had several),
    `why_not_rewritable()`, `replace_path(new, step=None)` and `rewrite(function, step=None)`;
    the step is named after the command's label by default. `rewrite` asks the function for
    every spelling before anything is written, so one that raises changes nothing.
  - **A Python exception** in `run` becomes the menu's toast with its message; in `applies` or
    `disabled` the command is left out of that menu. Python's commands are taken out before
    the interpreter ends: the app's when its scripting ends, a plain Python's at exit.
  - **Tests:** `python_assets_path_actions` (in `usdcc_python_tests`, the app's Python) is
    also run here in a plain Python 3.13, against OpenUSD built with Python and a module of the
    binding alone: it passes, and Python exits cleanly with commands still registered. The
    native plugin's check (`plugin_native_test.cpp`) is not built here.
- **The app's own commands are on the registry too** (2026-12-12), as one block shown the same
  way in every menu of a path: the asset field, the Attribute Editor's arc row, the Layer Editor,
  Dependencies, the Outliner's arcs, the USDA view's links and the Open dialog. Each menu used
  to have its own mix (Copy Path here, Open as Stage there, Show USDA in three of seven).
  - **Kept apart:** `addBuiltIn()` registers them under `usdcc.*` ids
    (`ensureBuiltInAssetPathActions()` in `asset_path_menu.cpp`, as they need Qt); `actions()`
    and `clear()` are the plugins' only, `add()` refuses a built-in's id, and `applicable()`
    lists the built-ins first with `builtIn` set, so the menu puts the separator between.
  - **Where the file is** is the context's new `state` (`Found`, `Missing`, `Resolving`,
    `Unknown`), set by each place from what it already knows (the field's lookup, the arc's
    and the Dependencies row's `missing`/`resolving`, a listed file in the Open dialog), and the
    reason a built-in is greyed: "The file can't be found", "The server hasn't answered yet",
    "Not found"; "Not a USD layer" for Open as Stage and the two Shows on a texture; "Not a file
    on this computer" for Show in the file manager on a server; and "It's this stage's root
    layer" for Open as Stage. Python sees `state` as `"found"`, `"missing"`, `"resolving"` or
    `"unknown"`, and the USDA view's place as `"text"` (`Place::Text`).
  - **An in-memory layer** gets the block (its identifier opens and shows) but no plugin's
    command: a resolver knows nothing of it.
  - **Gone from the menus:** the duplicate Copy Path and Copy Resolved Path in the asset field,
    and the old per-menu Show/Open entries. The Outliner's internal reference, which names no
    file, has Copy Prim Path instead of a greyed Open as Stage and Show USDA. Folders in the Open
    dialog keep Add to Favourites and Copy Path.
  - **Tests:** `asset_path_actions_built_in` (the lists kept apart) passes here; the menu tests
    (`asset_path_menu_*`, `composition_section_in_attribute_editor`, `prim_context_menu_*`,
    `asset_picker_item_menu_commands`, the USDA view's link menu) are updated and compiled for
    syntax, not run.
- **Several paths at once** (2026-12-12): selecting several files in Dependencies and
  right-clicking one of them gives a menu for them all: Select Prims Using Them, then the
  commands every one of them has.
  - **A command's `runMany`** (Python's `run_many`) gets every context in one call, for a
    command that does better with them together: one request to the server, one line per file
    on the clipboard (the built-in Copy Path and Copy Resolved Path do this). Without it, `run`
    runs on each in turn, stopping at the first that throws.
  - **Which commands:** `applicable(contexts)` keeps those every context has, in the first's
    order; one is greyed when any file's is, with that file's name before the reason
    ("wood.png: Not a USD layer").
  - **One question:** `confirmationText(action, contexts)` fills `{name}` and `{path}` with the
    first three and "and N more".
  - **One undo step:** the several-contexts `addAssetPathActions(menu, contexts, undo, stage)`
    runs the command inside one `applyAcrossLayers` over every context's site layers, named
    after the command; inside it each context writes directly and counts what it changed, so a
    command that wrote nothing leaves no step. The app's own commands, which write nothing, run
    outside it. One context is the single-path call, unchanged.
  - **Python:** `applicable_path_actions()` and `run_path_action()` take a list of contexts as
    well as one.
  - **Tests:** `asset_path_actions_many` passes here, also under the sanitizers; the Python test
    (`run_many`, a rewrite of two attributes, an error raised) passes in the plain-Python run;
    `asset_path_menu_several` (one undo step for two attributes, undone together) and the
    Dependencies panel's two-file menu are compiled, not run.
- **An example plugin** (2026-12-12):
  [src/plugins/versioned_files_example](../../src/plugins/versioned_files_example), in Python, for
  a studio's share where a file's versions sit side by side, numbered in their names
  (`chair_v003.usda`). No server needed.
  - **Commands:** Versions/Use Latest Version and Versions/Use Previous Version rewrite the
    path where it's written, each place keeping its own spelling, greyed with why ("Already the
    latest version (v004)", "No earlier version", or why it can't be rewritten). Copy as File URL
    uses `run_many` for one line per file.
  - **What it shows:** `schemes`, `applies`, `disabled`, `ctx.rewrite()` with the refused sites,
    and `run_many`. Its `disabled` lists the file's folder, which is quick on a local disk.
  - **Tests:** a plain-Python run of the plugin against the binding passes here: version
    parsing, the greyed reasons, rewrites of two attributes, and the URLs copied. A check that
    loads it in the app (`plugin_example` in `usdcc_python_tests`: the menu, one undo step, the
    commands gone after deactivation) is compiled for syntax, not run.
- **Not yet:** the context's `forget`, `can`, `pin` and `revision`
  (phases 2 and 3).

### 5.8 Commands for a server as built

*Built 2026-12-12, phase 5.*

- **The registry** is usdcc_usd's `ServerActions`
  ([server_actions.h](../../src/cpp/usd/include/usdcc/usd/server_actions.h)), without Qt, as `AssetPathActions` is: a `ServerAction` has an id, a label ("Group/Name" makes a
  submenu), the protocols it's for (lowercased; empty for every server), `run` and `applies`.
  Adding one with the same id again replaces it in its place; one whose `applies` throws is left
  out of the menu; `runServerAction()` gives back the error a command threw, which the menu shows
  in a toast.
- **The context** (`ServerActionContext`) says where it's run from (`Environment` or `Server`),
  the environment (empty from a row) and its servers, as `Endpoint`s: never a secret, a
  credential is an id. An environment's are its stacks' servers, each once, by scheme and name and
  each stack top first, then those of the environments it extends ([ASSET_SOURCES.md](../in-progress/ASSET_SOURCES.md) §4).
  A command is offered where one of those servers is one of its protocols.
- **The status bar's environment menu** has them after its own entries, for the environment
  checked there, before Asset Servers….
- **The Asset Servers editor's row menu** (right-click on a server) is Test, then the commands
  for that one server as the editor has it: edited, maybe not saved.
- **Python:** `usdcc.assets.add_server_action(id, label, run, applies=None, schemes=())`,
  `remove_server_action()`, `server_actions()`, `server_context(environment=None, server=None)`,
  `applicable_server_actions()` and `run_server_action()`. The context is
  `usdcc.assets.ServerContext`: `place`, `environment`, `servers`, `server(id)` and
  `servers_of(scheme)`; a server has `id`, `scheme`, `url`, `mirrors`, `credential`,
  `read_only`, `optional` and `options`. A plugin's commands go when it's turned off, as its path
  commands do.
- **Tests:** `asset_path_menu_server_actions` (the contexts, the menus, running one, one that
  fails) and the row menu in `asset_servers_editor_edits_and_saves`, in `usdcc_ui_tests`;
  `python_assets_server_actions` in `usdcc_python_tests`.
- **Built in:** "Manage Labels…" (§4.4, [REVISION_LABELS.md](REVISION_LABELS.md) §4.5).
  **Not yet:** "Open the Server's Web Page", which is the asset server plugin's to add. The page
  it would open exists since 2026-12-16 ([ASSET_SERVER_WEB.md](ASSET_SERVER_WEB.md)).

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
usdcc.assets.call("lib://show/Props/Crate/Crate.usd@12", "put_label", {"label": "approved", "revision": 12})
```

- **Credentials stay in C++,** in the protocol, as for every fetch and save.
- **A Python transport implements it too,** for a resolver whose protocol is in Python.
- **`call` resolves the path to its endpoint** as `stat` does, with the stage's environment or
  the one given.
- **The same operations are there for scripts,** in the app and in a plain Python, and for an
  MCP tool later ([MCP.md](../in-progress/MCP.md)).
- **It waits with the GIL released,** as the rest of `usdcc.assets` does. A command that calls it
  runs on a worker (§7).

### 6.2 What the user may do

- **A protocol says, per endpoint, what the user may do,** from what the server reported:
  `Transport::rights(endpoint) -> set<string>`, kept with the endpoint's other answers.
- **The asset server** reports them in `GET /api/v1`, which already says what it can do
  ([ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §5): this adds the user's own rights there (read, write,
  edit metadata, move labels, administer, §12).
- **`ctx.can()` reads only what's kept.** Unknown yet: the command is shown greyed out with
  "Asking the server…", and the menu is refreshed when the answer comes.

## 7. Threads and waiting

- **`applies`, `disabled`, `parse`, `withPin`** run on the main thread while a menu is built. No
  network, no file reads.
- **What needs the server** (revisions, rights) is asked on a worker as the panels' resolving is
  ([REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §10, `NoWait`), and fills the menu when it comes.
- **`run` is on the main thread.** A command that calls the server uses
  `usdcc.assets.in_background(fn, done)`, which shows the panel busy
  ([PANEL_BUSY.md](PANEL_BUSY.md)) and calls `done` on the main thread. A command that blocks
  freezes the app, as any menu action does.
- **`forget()` per path** is new in `usdcc_assets`: the resolver's answers and the lookups for
  those paths, then `AssetAnswers::changed`, which refreshes the panels. A moved label resolves
  to its new revision at the next resolve; open layers on it are offered a reload as the change
  feed does.

### 7.1 Calling the server as built

*Built 2026-12-12, phase 2. The asset server's own operations and rights report are not part of
it.*

- **[transport.h](../../src/cpp/assets/include/usdcc/assets/transport.h):** `call()`,
  `operations()` and `rights(endpoint, cancel)`. Each is "not supported" unless a protocol
  overrides it.
- **[server_calls.h](../../src/cpp/assets/include/usdcc/assets/server_calls.h), in
  `usdcc_assets`:**
  - `callUri()` finds the path's stack as a lookup does. With several endpoints, it calls the
    one that has the path; when none has it, the first. It goes through the mirrors as a fetch
    does.
  - `operationsOf()`.
  - `knownRights()` never waits. An endpoint it hasn't asked yet is asked on a worker, then
    `AssetAnswers::changed`. A server's answer is kept 10 minutes, a failure 30 seconds.
  - `rightsEndpoint()` is the endpoint the path came from, else the stack's first.
  - `forgetUris()` forgets the lookups and marks the panels' answers stale, then one
    `AssetAnswers::changed`. `forgetLookups()` forgets the rights too.
- **`ctx.can(right)`:**
  - **Unknown yet:** it throws `AskingServer`. The command is shown greyed out with "Asking the
    server…", and the open menu updates its entries when the answer comes.
  - **Allowed:** a local file, a server that doesn't report rights, or one that didn't answer.
    The server still refuses what it refuses, and the error comes back as a toast.
- **`ctx.forget()`** forgets the context's path.
- **Python:**
  - `usdcc.assets.call(path, operation, data=None, environment=None)` sends JSON and parses the
    answer. For an operation the protocol doesn't have, it raises `NotImplementedError`.
  - `operations(path)`.
  - `rights(path, environment=None, origin=None)` waits for the answer, and is `None` when the
    server doesn't say.
  - `forget(paths, environment=None)`.
  - `in_background(work, done=None)`: `work()` runs on a thread, `done(result)` on the main
    thread (a queued Qt call, or at once in a plain Python), and a failure is logged as a toast.
- **Not built yet:**
  - the panel shown busy while `in_background` works ([PANEL_BUSY.md](PANEL_BUSY.md));
  - a reload offered for open layers after a forget.
- **Tests:**
  - **Pass on Linux:** the `assets_call_*`, `assets_rights_*` and `assets_forgetting_*` tests
    (fake protocol, against the real `usdcc_assets`), `asset_path_actions_asking_the_server`,
    and the Python calls through the bindings in a harness module.
  - **Only compiled for syntax here, not run:** `asset_path_menu_updates_when_the_server_says`
    in `usdcc_ui_tests` and `python_assets_server_calls` in `usdcc_python_tests`.

## 8. Per-server settings

- **A protocol describes its endpoint options:** `Transport::optionFields()`, each with a key, a
  label, a type (text, number, choice, flag), a default and a tip.
- **The Asset Servers editor** shows them as fields under the URL, and keeps the raw list for
  keys no field names.
- **S3's** `region` and `bucketInHost` ([S3_RESOLVER.md](S3_RESOLVER.md) §6) are the first.
- **Small and separate:** nothing in §4 to §7 needs it.

### 8.1 Per-server settings as built

*Built 2026-12-12, phase 5.*

- **`OptionField`** ([transport.h](../../src/cpp/assets/include/usdcc/assets/transport.h)): `key`,
  `label`, `type` (`Text`, `Number`, `Choice`, `Flag`), `defaultValue`, `tip` and, for a choice,
  `choices`. `Transport::optionFields()` lists a protocol's, in the order shown; none by default.
  `Transport::urlHint()` is a line on what its URLs look like, shown above them.
- **The default is shown, never written:** a text or number field's placeholder; a choice's first
  entry, "(default: fast)"; a flag's starting state. An emptied field or a flag back at its default
  takes the key out; a flag that differs from it is written as `"true"` or `"false"`. A value a
  choice no longer offers stays, as an entry of its own.
- **The Asset Servers editor** builds the fields for the selected server from its protocol, under
  the mirrors, and lists every other key in **Other options** (`assetServersOtherOptions`), a
  key/value table with Add Option… and Remove Option. A key renamed there to one a field names
  moves to that field; a rename onto a key already set is undone. A protocol whose plugin isn't
  loaded has all its server's keys in the list, so nothing is lost. The fields' object names are
  `assetServersOption.<key>`.
- **S3's** are Region (text; empty, the store is asked) and Bucket in the host name (a flag, off),
  with its URL hint. They replace the editor's own S3 fields.
- **Tests:** `assets_s3_describes_its_options` in `usdcc_assets_tests`; the fields of each type, a
  raw key kept, edited and renamed onto a field, in `asset_servers_editor_edits_and_saves`.

## 9. Phases

| Phase | Work | Tests |
|---|---|---|
| **1. Commands** | `AssetPathActions`, the context with `site` and `replace_path`, `Host::addAssetPathAction`, `usdcc.assets.add_path_action`; the asset field's ⋯ menu; Layer Editor, Dependencies, arcs, Open dialog; the Plugins panel's listing | A command on one scheme only; greyed with its reason; `replace_path` undone in one step; a command raising, toasted; a plugin reloaded, its commands replaced |
| **2. Calling the server** | `Transport::call`, `operations`, `rights`; `usdcc.assets.call`, `in_background`; `forget()` per path | A call with a login, from Python, no token seen; a refused call; rights unknown then known, the menu refreshed |
| **3. Revisions** | `Versioning`, its Python side; the revision button, the column, Pin to This Revision, Use Newest; the Open dialog's choice | A pin changed and undone; `@approved` pinned to its number; a relative path in a pinned item offered nothing; a slow server leaves the menu usable |
| **4. With the asset server** | Its protocol plugin's `Versioning`, `call` (`move_label`, `history`) and commands: Approve, Move Label…, Show History…, Copy Link to This Revision | Against the real server ([ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §14) |
| **5. Settings and servers** (*built*, §5.8, §8.1) | `optionFields`; server commands | S3's options as fields; a raw key kept |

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
   `run_many` lets a plugin choose; whether that's worth the second call is open. *Built both
   ways (§5.7): `run` per row unless the command gives `run_many`; the built-in copies use it.*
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
