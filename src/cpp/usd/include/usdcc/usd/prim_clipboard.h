#pragma once

// Copy, Cut, Paste and Duplicate for prims (docs/COPY_AND_FLATTEN.md §4): the selection as
// a snapshot on the system clipboard, and that snapshot copied into a stage. The copying
// itself is prim_copy.h's.

#include "usdcc/core/export.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/prim_copy.h"
#include "usdcc/usd/stage.h"

#include <pxr/usd/sdf/path.h>

#include <QKeySequence>
#include <QString>

#include <functional>
#include <vector>

class QKeyEvent;
class QMenu;
class QWidget;

namespace usdcc::usd {

class StageManager;
class UndoManager;

namespace prim_clipboard {

// The clipboard format a snapshot's USDA text is under. The same text is there as plain
// text too, for a text editor, and plain text that is a USDA file can be pasted.
inline constexpr const char* kMimeType = "application/x-usdcc-usda";

enum class Command {
    Copy,
    Cut,
    Paste,
    Duplicate,
};

// Puts the prims at `paths` on the clipboard, as authored. Returns why not, empty when done.
USDCC_USD_UI_API QString copy(const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths);

// Copies them, then deletes them as the Delete key does, asking what that asks: the undo
// step is the delete's. Returns why not; nothing is deleted when the copy fails, and the
// clipboard keeps the prims when the delete is cancelled.
USDCC_USD_UI_API QString cut(UndoManager& undo, StageManager* stageManager, const StageRefPtr& stage,
                             const std::vector<PXR_NS::SdfPath>& paths, QWidget* dialogParent);

// Whether the clipboard holds prims.
USDCC_USD_UI_API bool canPaste();

// Where a paste goes for this selection: under the one selected prim, else under the
// stage's default prim, else at the root. `problem` says why it can't go there.
USDCC_USD_UI_API prim_actions::CreateTarget pasteTarget(const StageRefPtr& stage,
                                                        const std::vector<PXR_NS::SdfPath>& selection);

// Copies the clipboard's prims under pasteTarget() for `selection`, as one undo step. The
// stage's selection stays as it is, so a second paste lands beside the first and not
// inside it.
USDCC_USD_UI_API prim_copy::Copied paste(UndoManager& undo, const StageRefPtr& stage,
                                         const std::vector<PXR_NS::SdfPath>& selection,
                                         const prim_copy::Options& options = {});

// Copies each of the prims beside itself (Chair1 next to Chair), as one undo step, and
// selects the copies. The clipboard is left alone.
USDCC_USD_UI_API prim_copy::Copied duplicate(UndoManager& undo, StageManager* stageManager, const StageRefPtr& stage,
                                             const std::vector<PXR_NS::SdfPath>& paths);

// Why `command` can't run on `selection`, empty when it can: what greys a menu entry out,
// as its tooltip.
USDCC_USD_UI_API QString whyNot(Command command, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& selection);

// Runs `command` on `selection`: what a key and a menu entry do. What goes wrong is shown
// as a toast. Returns whether it was done. `stageManager` is whose selection Cut and
// Duplicate change; it may be null.
USDCC_USD_UI_API bool run(Command command, UndoManager& undo, StageManager* stageManager, const StageRefPtr& stage,
                          const std::vector<PXR_NS::SdfPath>& selection, QWidget* dialogParent);
// The same on the stage's selection in `stageManager`.
USDCC_USD_UI_API bool run(Command command, UndoManager& undo, StageManager* stageManager, const StageRefPtr& stage,
                          QWidget* dialogParent);

// The key of a command: the system's for Copy, Cut and Paste, Ctrl+D for Duplicate.
USDCC_USD_UI_API QKeySequence shortcut(Command command);
// Whether `event` is a press of that key, or of another the system has for the command.
USDCC_USD_UI_API bool matches(const QKeyEvent& event, Command command);

// The menu the entries are added to.
enum class Where {
    PrimMenu,    // a prim's context menu
    MenuBar,     // a menu of the menu bar
    EmptySpace,  // the context menu of the space under the Outliner's rows
};

// Adds Cut, Copy, Paste and Duplicate to `menu`, each running on the selection of the stage
// `stage` returns when it is chosen. Each time the menu is about to show, an entry that
// can't run is greyed out, with whyNot() as its tooltip. Where::EmptySpace gets Paste alone,
// which acts as with nothing selected, whatever is.
//
// The entries show their keys and don't own them: the keys belong to the Outliner and the
// viewport, as other panels use the same ones for their own content. In the menu bar
// macOS would make a shown key a key of the whole window: there the entries show none.
USDCC_USD_UI_API void addMenuEntries(QMenu* menu, UndoManager* undo, StageManager* stageManager,
                                     std::function<StageRefPtr()> stage, QWidget* dialogParent,
                                     Where where = Where::PrimMenu);

}  // namespace prim_clipboard
}  // namespace usdcc::usd
