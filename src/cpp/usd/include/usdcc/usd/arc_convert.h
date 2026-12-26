#pragma once

// The menu entries that make a reference a payload and a payload a reference
// (docs/done/COMPOSITION_ARCS.md §9), for one arc and for many. prim_actions does the edit;
// this asks before a reference loses its custom data, and says what a conversion of many
// did.

#include "usdcc/core/export.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/stage.h"

#include <pxr/usd/sdf/path.h>

#include <functional>
#include <vector>

class QAction;
class QMenu;
class QWidget;

namespace usdcc::usd {

class UndoManager;

namespace arc_convert {

// Converts `arc` of the prim at `path`. A reference with custom data is asked about first,
// naming the keys a payload can't carry. False when it's refused or cancelled.
USDCC_USD_UI_API bool convertAsking(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc,
                                    QWidget* dialogParent);

// Converts `arcs` and shows a notification that counts what was converted and what was
// left alone.
USDCC_USD_UI_API prim_actions::ArcConversion convertReporting(UndoManager& undo, const StageRefPtr& stage,
                                                              const std::vector<prim_actions::PrimArc>& arcs);

// "Change to Payload" for a reference, "Change to Reference" for a payload: nothing for
// another kind of arc. Disabled, with why as its tooltip, for an arc that can't be
// converted. The conversion runs once the menu has closed, as it can rebuild the menu's
// owner. `context` is what the action belongs to.
USDCC_USD_UI_API QAction* addEntry(QMenu* menu, QObject* context, UndoManager* undo, const StageRefPtr& stage,
                                   const PXR_NS::SdfPath& path, const ArcInfo& arc, QWidget* dialogParent);

// "Convert References to Payloads" and "Convert Payloads to References", for the arcs
// `arcs` gives for a kind: asked for when the menu is built, to grey out an entry with
// nothing to convert, and again when it's chosen. The conversion runs at once, inside the
// menu: `context` may be the menu itself.
USDCC_USD_UI_API void addBulkEntries(QMenu* menu, QObject* context, UndoManager* undo, const StageRefPtr& stage,
                                     std::function<std::vector<prim_actions::PrimArc>(ArcInfo::Type)> arcs);

}  // namespace arc_convert
}  // namespace usdcc::usd
