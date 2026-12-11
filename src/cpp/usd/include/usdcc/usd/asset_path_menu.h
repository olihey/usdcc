#pragma once

// Commands on an asset path in a menu (docs/ASSET_PATH_ACTIONS.md §5.4): the panels that show a
// path build its context (asset_path_actions.h), make its rewrites an undo step, and add the
// commands that apply to their own menu.

#include "usdcc/core/export.h"

#include "usdcc/usd/asset_path_actions.h"
#include "usdcc/usd/stage.h"

class QMenu;
class QWidget;

namespace usdcc::usd {

class UndoManager;

// Makes `context`'s rewrites one undo step on `stage`'s history, recording every layer its
// sites are in, which needn't be the edit target (§5.6). `undo` must outlive the context; the
// stage needn't: a rewrite after it closed writes nothing.
USDCC_USD_UI_API void bindAssetPathUndo(AssetPathContext& context, UndoManager& undo, const StageRefPtr& stage);

// The commands that apply to `context`, at the end of `menu`, after a separator when it has
// entries already: "Group/Name" in a submenu, a greyed one with its reason as its tooltip.
// One with a question asks it first; one that fails says so in a toast. How many were added.
USDCC_USD_UI_API int addAssetPathActions(QMenu* menu, const AssetPathContext& context, QWidget* dialogParent = nullptr);

}  // namespace usdcc::usd
