#pragma once

// Commands on an asset path in a menu (docs/ASSET_PATH_ACTIONS.md §5.4): the panels that show a
// path build its context (asset_path_actions.h), make its rewrites an undo step, and add the
// commands that apply to their own menu.

#include "usdcc/core/export.h"

#include "usdcc/usd/asset_path_actions.h"
#include "usdcc/usd/server_actions.h"
#include "usdcc/usd/stage.h"

#include <QString>

#include <functional>
#include <string>
#include <vector>

class QMenu;
class QWidget;

namespace usdcc::usd {

class UndoManager;

// Makes `context`'s rewrites one undo step on `stage`'s history, recording every layer its
// sites are in, which needn't be the edit target (§5.6). `undo` must outlive the context; the
// stage needn't: a rewrite after it closed writes nothing.
USDCC_USD_UI_API void bindAssetPathUndo(AssetPathContext& context, UndoManager& undo, const StageRefPtr& stage);

// The commands that apply to `context`, at the end of `menu`, after a separator when it has
// entries already: the app's own block (ensureBuiltInAssetPathActions()), then after another
// separator the plugins'. "Group/Name" in a submenu, a greyed one with its reason as its
// tooltip. One with a question asks it first; one that fails says so in a toast. How many were
// added.
USDCC_USD_UI_API int addAssetPathActions(QMenu* menu, const AssetPathContext& context, QWidget* dialogParent = nullptr);

// The server commands that apply to `context` (§5.5, server_actions.h), at the end of `menu`,
// after a separator when it has entries already; "Group/Name" in a submenu. One that fails says
// so in a toast. How many were added. The status bar's environment menu and the Asset Servers
// editor's row menu.
USDCC_USD_UI_API int addServerActions(QMenu* menu, const ServerActionContext& context);

// The app's own block alone, for a place that writes nothing yet (Add Input's field): no
// plugin's command, which might mean to rewrite the path.
USDCC_USD_UI_API int addBuiltInAssetPathActions(QMenu* menu, const AssetPathContext& context,
                                                QWidget* dialogParent = nullptr);

// The same for several paths (several Dependencies rows): the commands every one of them has,
// each run once on them all (`runMany`, else `run` on each) after one question, and all their
// rewrites one undo step on `stage`, named after the command. `undo` must outlive the menu; the
// contexts' own rewriters are not used. One context is the call above, bound to `undo`.
USDCC_USD_UI_API int addAssetPathActions(QMenu* menu, const std::vector<AssetPathContext>& contexts, UndoManager* undo,
                                         const StageRefPtr& stage, QWidget* dialogParent = nullptr);

// The app's own commands, the same block in every menu of a path (§5.4), each greyed with its
// reason where it can't be done: Open as Stage (not in the Open dialog), Show USDA, Show Prims,
// Show in the file manager, Copy Path (as written) and Copy Resolved Path (when it differs);
// for a path with revisions (§4.2), Revision ▸, Pin to This Revision, Use Newest, Show History...
// and Copy Link to This Revision; and where the path's server has the asset server's operations
// (§4.4), Publish..., Approve This Revision and Move Label..., each sent on a worker. Added once;
// addAssetPathActions() makes sure of it.
USDCC_USD_UI_API void ensureBuiltInAssetPathActions();

// The revisions of `context`'s path as `menu`'s entries (§4.2): Newest, the labels, then the
// revisions with who, when and the note, the one it's pinned to checked. "Loading…" until the
// server has said, and filled again each time it answers until the menu closes. Picking one
// calls `pick` with its undo text ("Pin to Revision 12") and the path pinned so.
USDCC_USD_UI_API void fillRevisionMenu(QMenu* menu, const AssetPathContext& context,
                                       std::function<void(const QString& what, const std::string& path)> pick);

// Which revision `context`'s path is, in a few words, for a field's second line, a column or a
// tooltip: "@approved → 12 · newer: 14", "@12", "newest → 14". Its pin alone while the server is
// asked or couldn't say; empty for a path without revisions.
USDCC_USD_UI_API QString revisionSummary(const AssetPathContext& context);

}  // namespace usdcc::usd
