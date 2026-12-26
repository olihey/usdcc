# Studio Configs

One JSON file a studio hosts on a share or a web server, read when usdcc starts. It locks
settings the user then can't change, gives other settings their starting value, and adds
folders of plugins, startup scripts, workspaces, validation rules and themes, plugins every
seat must run, asset servers and environment variables. Several configs apply at once: a
facility's, a show's, a department's.

Status: **built** (2026-11-29), in the app and in `usdcc_node`.

## 1. What there was before

Separate hooks, most of them environment variables a launch script sets, and nothing that
locks a setting:

| Area | Hook | Still works |
|---|---|---|
| Asset servers | `USDCC_ASSETS_CONFIG`, `USDCC_ASSET_ENV` ([REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §4) | Yes |
| Plugins | `USDCC_PLUGIN_PATH`, `--plugin-path` ([PLUGINS.md](PLUGINS.md) §1) | Yes |
| Workspaces | `USDCC_WORKSPACE_PATH` ([WORKSPACES.md](WORKSPACES.md) §5) | Yes |
| Validation rules | `USDCC_VALIDATION_PATH` | Yes |
| Startup scripts | Only the user's folder and `--script` | Yes |
| Preferences | Only the user's `usdcc.ini` | Yes |

A studio config doesn't replace them. The variables add to what the configs give; none of
them overrides a locked setting.

## 2. Finding the configs

Read in this order, which is also the order they apply in (§4), **general to specific**:

1. **The machine's folder**: every `*.json` in it, in name order. For IT to deploy, with no
   launcher involved.

   | Platform | Folder |
   |---|---|
   | Windows | `%PROGRAMDATA%\usdcc\studio.d` |
   | macOS | `/Library/Application Support/usdcc/studio.d` |
   | Linux | `/etc/usdcc/studio.d` |

2. **`USDCC_STUDIO_CONFIG`**: paths and `https://` URLs separated by `;`, on every platform.
   Not `:`, which a URL and a Windows drive letter have.
3. **`--studio-config <file>`**: a path or URL, repeatable.
4. **A config's `include`** (§3): each one right after the config that names it, then its own.

- **A relative path** on the command line or in the variable is relative to the working folder;
  in a config, to that config's file, or to its URL.
- **Read once:** a config listed twice, or one that includes itself through others, is read the
  first time and skipped after that. Includes go eight deep at most.
- **A test profile** (`USDCC_TEST_PROFILE`) doesn't read the machine's folder, so a test runs the
  same on every machine.
- **Not `webdav://` or `s3://`:** those are set up by the configs themselves.

**Required.** A config that can't be read is skipped with a warning, and the rest still apply,
unless it was named as required: then usdcc says which one and doesn't start (`usdcc_node` exits
with 1). Whether a config is required is said where it is named, never in the config, which
can't be asked when it can't be read:

- `USDCC_STUDIO_CONFIG_REQUIRED=1` makes every config of the variable and of `--studio-config`
  required;
- an `include` entry says `"required": true`;
- a machine's file is never required: it is there, or it wasn't put there.

## 3. The file

```json
{
  "name": "studio-a",
  "label": "Studio A",
  "info": { "support": "https://wiki.studio-a.example/usdcc", "message": "Ask #pipeline about locked settings." },
  "settings": { "Color/config": "//nas/ocio/config.ocio", "USD/pluginFolders": ["//nas/usd/schemas", "//nas/usd/resolver"] },
  "defaults": { "Appearance/theme": "Studio A Dark", "Appearance/uiScale": 110 },
  "plugins": { "folders": ["plugins"], "required": ["com.studio-a.pipeline"] },
  "scripts": { "startup": ["startup"] },
  "workspaces": { "folders": ["workspaces"], "default": "studio.layout" },
  "validation": { "folders": ["rules"] },
  "themes": { "folders": ["themes"] },
  "assets": { "config": "assets.json", "environment": "prod" },
  "env": { "VRAY_AUTH_CLIENT_FILE_PATH": "//nas/licences/vray", "PATH": "//nas/tools/bin;${PATH}" },
  "include": [ "shows/show-a.json", { "url": "https://studio-a.example/usdcc/lighting.json", "required": true } ],
  "keepCopy": false
}
```

| Key | Meaning |
|---|---|
| `name` | Its alias: lowercase letters, digits, `-`, `_` and `.`. Its asset servers are named with it (`studio-a/prod`). None: made from the file's name. Two configs can't have the same one; the second isn't used |
| `label` | What people read ("Set by Studio A"). None: the name |
| `info` | `support`, an `http(s)://` link, and `message`, a line of plain text (§10) |
| `settings` | Locked settings, by key (§5) |
| `defaults` | Starting values, by key (§5) |
| `plugins` | `folders` of plugins, and the ids that are `required` (§7) |
| `scripts` | `startup`: folders of startup scripts (§7) |
| `workspaces` | `folders` of workspace files, and the `default` workspace's id (§7) |
| `validation` | `folders` of validation rules (§7) |
| `themes` | `folders` of theme files (§7) |
| `assets` | `config`, an asset servers file by path or URL, and the `environment` to start in (§7) |
| `env` | Environment variables to set (§8) |
| `include` | Other configs: a path or URL, or `{ "path" or "url", "required" }` |
| `keepCopy`, `keepCopyDays` | Whether a copy of a config fetched from a URL may be kept (§6) |

- **Unknown keys are ignored,** so a newer usdcc's additions don't break an older one.
- **A mistake in a key usdcc knows** (text where a list belongs) keeps the whole config from being
  used, with every mistake said in the log, one a line. Half a studio's rules would be worse
  than none.
- **A setting's value** is `true` or `false`, a number, text, or a list of text, which is one
  folder list (joined with `;`, as `USD/pluginFolders` stores it).

## 4. Several at once

Every config that could be read applies, in the order of §2.

| What | Rule |
|---|---|
| Locked `settings` | The **first** config to lock a key wins. A later one with another value is a warning in the log; the same value is no conflict |
| `defaults` | The **last** config wins, so a show refines the facility's starting value |
| A lock and a default for one key | The lock is the value; the default is what the setting would go back to |
| Folders, required plugins | Joined in order, each once |
| `workspaces.default`, `assets.environment` | The last config that gives one |
| `env` | Set in order; a later config sees what an earlier one set (§8) |
| Two plugins with one id | The first folder wins, as before ([PLUGINS.md](PLUGINS.md) §1) |

So a facility's machine-wide file can lock what must hold everywhere, and a show's file can
add to it and change the defaults, but not undo a lock.

**There is no per-stage scope.** Two unrelated studios' configs both apply to everything open.
Working for one studio at a time is a matter of which list usdcc is started with.

## 5. Settings: locked, and defaults

Any setting of the registry ([SETTINGS.md](SETTINGS.md) §4), a plugin's and a render delegate's
included, by its key.

**Locked** (`settings`):

- The setting has the studio's value. `Settings::setValue()` and `reset()` change nothing.
- **Never written to `usdcc.ini`.** The user's own value stays stored, and is back once the lock
  is gone.
- **In Settings,** the row's editor is off, Reset is hidden, and a line says *Set by Studio A,
  and can't be changed here*, with that config's `info` message and a **Help** link to its
  `support` page. *Reset Page to Defaults* leaves it.
- **In Python,** `usdcc.settings.set()` raises `PermissionError`; `info()` has `locked` and
  `locked_by`.
- **A setting defined later** (a plugin's at activation, a renderer's when the dialog opens)
  is locked from the moment it is defined.
- **The Peers relay** ([PEERS.md](PEERS.md) §14.6): `Peers/relayUrl` and `Peers/relayToken`
  give the studio's relay, as they did when usdcc had one relay. It is the first of Settings >
  Peers > Edit Relays..., under the config's name (or `Peers/relayName`), with the same *Set by
  Studio A* line and its locked cells off. A user can add relays of their own after it; a
  config that also locks `Peers/relays` to `[]` allows none. A config can give this one relay
  only.

**Defaults** (`defaults`):

- Replace the setting's own default: what it has until the user changes it, what Reset goes
  back to, and what `isDefault()` goes by. Reset's tooltip says *Back to Studio A's default*.
- `info()` has `default_by`.

**A value the setting doesn't take** (out of range, the wrong type, not one of the choices) is
left out, and so is one for a key no setting has. Once everything is defined, after the
startup scripts, each is a warning in the log: a mistyped key would otherwise do nothing,
silently.

`usdcc::core::Settings` knows nothing of studios: `setManaged(locked, defaults)` takes values
by key with the name of who gives them, and `loadStudio()` (`startup.cpp`) fills it.

## 6. A config from a URL, and copies

- **`https://` only,** fetched without a login, at each start. Redirects are followed on the
  same host. A config over 4 MB isn't taken.
- **Held in memory.** Nothing of a fetched config is written to disk, and a locked value isn't
  in `usdcc.ini` either (§5): a studio's internal paths and host names don't stay on a seat.
- **`"keepCopy": true`** lets usdcc keep the text as it was served, in `studio-configs` in the
  user's data folder. It is used while the URL can't be reached, or serves something that
  isn't a config, and Help > About says so. `"keepCopyDays"` is how old it may be; none: any
  age.
- **Once a config stops saying `keepCopy`,** its copy is removed at that start.
- **Unreachable, with no copy:** the config isn't used (§2, *Required*). Its locks don't hold
  for that session, which is the price of keeping nothing.
- **A file on a share** was never copied, and behaves the same: unreachable, it isn't used.

**Where a studio's data still reaches the disk:** the log names each config's path or URL,
its name, and the variables it sets at debug level. That is what a seat is debugged with.

## 7. What a config adds

Folders are relative to the config's file. A config fetched from a URL can't name a folder
beside it: a relative one is left out with a warning; an absolute one is fine.

| Section | What it does | Where it goes in the order |
|---|---|---|
| `plugins.folders` | Folders of plugin folders | After `--plugin-path` and `USDCC_PLUGIN_PATH`, before the user's own ([PLUGINS.md](PLUGINS.md) §1). Listed fixed in Settings > Plugins > Plugin folders, as *Studio A's plugins* |
| `plugins.required` | Plugins every seat runs | See below |
| `scripts.startup` | Every `*.py` directly in the folder, in name order | Before the user's startup scripts ([SCRIPTING.md](SCRIPTING.md) §6). The folder is on `sys.path` |
| `workspaces.folders` | Workspace files | After the user's own and Settings' folders, before `USDCC_WORKSPACE_PATH` and the shipped ones ([WORKSPACES.md](WORKSPACES.md) §5) |
| `workspaces.default` | The workspace a seat starts in | Only until the user picks one |
| `validation.folders` | Validation rules in Python | After the user's, Settings' and `USDCC_VALIDATION_PATH`'s |
| `themes.folders` | Theme files ([THEMES.md](THEMES.md) §2) | Before the user's own: of two themes with one name the studio's is used, so a locked `Appearance/theme` means the studio's theme |
| `assets.config` | An asset servers file | A read-only source named after the config ([ASSET_SOURCES.md](../in-progress/ASSET_SOURCES.md) §3) |
| `assets.environment` | The environment a stage opens in | Only when the user's own file names none; `USDCC_ASSET_ENV` still wins |

**Required plugins.**

- Can't be turned off: in View > Side Panels > Plugins the check box is fixed, and its tooltip
  says who requires it. One the user had turned off before runs again.
- **One that isn't running** (not in any folder, refused, failed) is an error toast that stays
  until dismissed, once per start, naming the config.
- **A crash still turns it off.** A plugin that ended the last start while activating is
  disabled, required or not, so usdcc can start; the user turns it back on.
- `--no-plugins` loads none of them, and says nothing: it is for starting clean.

**Startup scripts.** A folder that isn't there (a share that's offline) is a warning, and isn't
created. `--no-startup-scripts` skips the studio's too.

**Asset servers.**

- Each config's file is a source under the config's `name`, as if the user had added it, but
  not in the user's `assets.json`: Asset Servers lists it read-only, and Remove is off.
- **A personal source can't take a studio config's alias;** it isn't used, and says why.
- **Logins** stay in the system keychain, under `studio-a/<id>`, as every source's.
- **Its copy follows `keepCopy`** (§6): a servers file served from a URL is held in memory
  unless the config says otherwise, where a source the user added is kept in a file.
- **A seat with no `assets.json`** still gets the studio's servers.

## 8. Environment variables

```json
"env": { "PATH": "//nas/tools/bin;${PATH}", "ARNOLD_LICENSE_ORDER": "network" }
```

- **`${NAME}`** is that variable's value before this config; `$${` is a literal `${`. A
  variable that isn't set is empty.
- **Within one config** every value sees the environment as it was before that config, so the
  order of the keys doesn't matter. A later config sees what an earlier one set.
- **They replace what the launch environment had.**
- **Set right after the log file opens,** before the settings are read and before the plugins,
  the renderers and Python start.
- **Too late for** what usdcc reads before that (`USDCC_LOG`, `USDCC_LOG_STDERR`, `USDCC_GL_DEBUG`,
  `USDCC_TEST_PROFILE`) and for what OpenUSD reads when its libraries load
  (`PXR_PLUGINPATH_NAME`). For USD plugin folders, lock or default `USD/pluginFolders`, which
  registers them ([USD_RUNTIME.md](USD_RUNTIME.md) §3).
- **`USDCC_STUDIO_CONFIG` and `USDCC_STUDIO_CONFIG_REQUIRED` aren't set:** they are what finds
  the configs.

## 9. The render node

`usdcc_node` reads the same configs at the same point of its start (`loadStudio()` is shared,
[RENDER_NODE.md](../in-progress/RENDER_NODE.md) §3.1), with `--studio-config` too. So a node has the studio's
locked settings, plugins, asset servers and variables.

- **Startup scripts aren't run:** a node runs none.
- **A required plugin that isn't running** is a warning in the node's log, not an error: one that
  adds a panel can't in a program with no window.
- **A key no setting has isn't reported:** a node defines none of the app's interface settings,
  which a studio locks all the same. A value a setting doesn't take still is.
- **`--set`** on a locked key changes nothing, as any other write.

## 10. Seeing what's in effect

- **Help > About > Studio configs:** each config found, used or not, in order, with its file or
  URL, where it was named (the machine's folder, the variable, the command line, "included
  by"), its state (*In use*, *In use, from its copy of ...*, *Not used: ...*), and its `info`
  message and support link. **Copy** includes them.
- **The log,** at the start: a line per config, a warning for each that isn't used, for a lock
  that lost to an earlier one, and for whatever was left out.
- **Text from a config is shown as plain text.** Only `info.support` is a link, and it opens in
  the browser on a click.

## 11. Limits

- **Not a security boundary.** A user who controls how usdcc is started can leave the variable
  out, and a Python script can do anything. The machine's folder, writable only by an
  administrator, is the strongest form. It keeps honest seats consistent.
- **No login for a config's URL.** It is fetched anonymously; a config that needs one goes on a
  share. (An asset servers file it names can have one, as any source.)
- **Not signed.** `https://` is the protection, as for asset sources ([ASSET_SOURCES.md](../in-progress/ASSET_SOURCES.md) §7).
- **Read at the start only.** A change to a config takes effect at the next start.
- **Standalone tools** (usdview with a protocol plugin) don't read studio configs: only usdcc and
  `usdcc_node` call the loader.

## 12. Code

| Part | Where |
|---|---|
| Reading, finding, merging, the process-wide result | `usdcc/assets/studio_config.h`: `StudioConfig::parse()`, `loadStudioConfigs()`, `Studio::merge()`, `studio()`. In `usdcc_assets`, which has the JSON reader and the HTTP client and needs neither Qt nor `usdcc_core` |
| The start | `loadStudio()` and `logStudioSettingProblems()` in `src/cpp/app/src/startup.cpp`, called by `main.cpp` and `usdcc_node` |
| Locks and defaults | `Settings::setManaged()`, `isLocked()`, `lockedBy()`, `defaultBy()`, `managedProblems()` |
| The dialog's rows | `SettingsDialog::buildPage()`, object name `settingLocked` |
| Python | `settings_set`, `settings_info` in `app_module.cpp` |
| Plugins | `PluginManager::Options::required`, `requiredBy()`, `requiredProblems()` |
| Startup scripts | `runStudioStartupScripts()` |
| Workspaces, themes, validation | `WorkspaceLibrary::folders()`, `WorkspaceController`, `theme.cpp`'s `fileThemes()`, `ValidationRuleFiles::defaultFolders()` |
| Asset servers | `loadSources()` and `Config::loadDefault()`; `SourceEntry::studio` and `keepCopy` |
| About | `AboutDialog::currentStudioConfigs()` |

## 13. Tests

| Suite | Tests | Covers |
|---|---|---|
| `usdcc_assets_tests` | `studio_config_*` | The file and its mistakes; the order, includes, loops, two of one name; the merge rules; variables; a URL with and without a copy, a broken new version, a copy past its days; asset servers as sources, in memory and in a file |
| `usdcc_tests` | `settings_managed_*` | Locks, defaults, a lock over a default, values that don't fit, the user's value coming back |
| `usdcc_ui_tests` | `settings_dialog_locked_rows`, `about_dialog` | The locked row, its note and link; the studio's default on Reset; About's list |
| `usdcc_python_tests` | `plugin_required_by_a_studio_config`, `startup_scripts_of_a_studio` | Required plugins, off only after a crash; the scripts' order and a missing folder |

Not covered by a test: the start itself (`loadStudio()` in the running app), which was checked
by hand.

## 14. Later

- **Plugin registries** in a config: the studio's registries, `only` and `install`
  ([PLUGIN_REGISTRY.md](../planned/PLUGIN_REGISTRY.md) §5.3), once that phase is built.
- **A login for a config's URL:** planned in [ACCOUNTS.md](../planned/ACCOUNTS.md) §7, for an `include`.
- **A signature** on a config, with the key pinned on the machine.
- **Changes without a restart.**
