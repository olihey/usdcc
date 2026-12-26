#pragma once

// Copy, Cut, Paste and Duplicate for prims (docs/in-progress/COPY_AND_FLATTEN.md §4): the selection
// as a snapshot on the system clipboard, and that snapshot copied into a stage, which may be
// another one (docs/in-progress/CROSS_STAGE.md §6.1). The copying itself is prim_copy.h's.

#include "usdcc/core/export.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/prim_copy.h"
#include "usdcc/usd/stage.h"

#include <pxr/usd/sdf/path.h>

#include <QByteArray>
#include <QKeySequence>
#include <QString>

#include <functional>
#include <string>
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

// The clipboard format that says where the prims are from, beside the snapshot.
inline constexpr const char* kOriginMimeType = "application/x-usdcc-prim-origin";

enum class Command {
    Copy,
    Cut,
    Paste,
    Duplicate,
};

// Where prims on the clipboard are from (docs/in-progress/CROSS_STAGE.md §3).
struct Origin {
    qint64 process = 0;                  // the usdcc that copied them, 0 when nothing says
    long stage = -1;                     // Stage::cacheId() of the source, in that process
    std::string rootLayer;               // the source's root layer identifier
    bool savedFile = false;              // whether that layer is a file, and not an unsaved stage
    std::vector<PXR_NS::SdfPath> paths;  // the prims, as the source has them
    bool cut = false;                    // they were cut: the source no longer has them
    QString id;                          // tells one copy or cut from the next

    bool known() const { return process != 0; }
    // Whether they were copied in this usdcc. Only then does `stage` name a stage here.
    USDCC_USD_UI_API bool fromThisProcess() const;
    // The source's name for a message: its root layer's, "set.usda".
    USDCC_USD_UI_API QString stageName() const;
    // Whether they are from `stage`, as it is open in this usdcc.
    USDCC_USD_UI_API bool isStage(const PXR_NS::UsdStageRefPtr& stage) const;
};
// Where prims of `stage` at `paths` are from, with an id of its own: for a copy of them, and
// for a drag, which carries it beside the paths so that another stage's tree doesn't take
// them for its own.
USDCC_USD_UI_API Origin originFor(const PXR_NS::UsdStageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths);
// An origin as the bytes under kOriginMimeType, and back. Bytes that aren't one give an
// origin that isn't known().
USDCC_USD_UI_API QByteArray originData(const Origin& origin);
USDCC_USD_UI_API Origin originFromData(const QByteArray& data);
// Where the clipboard's prims are from. Not known() for plain USDA text and an empty
// clipboard.
USDCC_USD_UI_API Origin origin();

// Puts the prims at `paths` on the clipboard, as authored. Returns why not, empty when done.
USDCC_USD_UI_API QString copy(const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths);

// Copies them, then deletes them as the Delete key does, asking what that asks: one undo
// step, "Cut Chair". Returns why not; nothing is deleted when the copy fails. When the
// delete is cancelled the clipboard keeps the prims, as copied and not as cut.
USDCC_USD_UI_API QString cut(UndoManager& undo, StageManager* stageManager, const StageRefPtr& stage,
                             const std::vector<PXR_NS::SdfPath>& paths, QWidget* dialogParent);

// Whether the clipboard holds prims.
USDCC_USD_UI_API bool canPaste();

// Where a paste goes for this selection: under the one selected prim, else under the
// stage's default prim, else at the root. `problem` says why it can't go there.
USDCC_USD_UI_API prim_actions::CreateTarget pasteTarget(const StageRefPtr& stage,
                                                        const std::vector<PXR_NS::SdfPath>& selection);

// What a paste did. Cut prims pasted into another stage are a move in two undo steps, one
// on each stage's stack (docs/in-progress/CROSS_STAGE.md §9), and `moved` then says so for the
// user: "Moved Chair to shot_020.usda". Only the first paste of a cut is a move.
struct Pasted : prim_copy::Copied {
    QString moved;
    QString movedFrom;  // the name of the stage they were cut from
};

// Copies the clipboard's prims under pasteTarget() for `selection`, as one undo step. The
// stage's selection stays as it is, so a second paste lands beside the first and not
// inside it.
USDCC_USD_UI_API Pasted paste(UndoManager& undo, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& selection,
                              const prim_copy::Options& options = {});

// Copies each of the prims beside itself (Chair1 next to Chair), as one undo step, and
// selects the copies. The clipboard is left alone.
USDCC_USD_UI_API prim_copy::Copied duplicate(UndoManager& undo, StageManager* stageManager, const StageRefPtr& stage,
                                             const std::vector<PXR_NS::SdfPath>& paths);

// Why `command` can't run on `selection`, empty when it can: what greys a menu entry out,
// as its tooltip.
USDCC_USD_UI_API QString whyNot(Command command, const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& selection);

// Runs `command` on `selection`: what a key and a menu entry do. What goes wrong is shown
// as a toast, and so is a move between two stages. Returns whether it was done.
// `stageManager` is whose selection Cut and Duplicate change; it may be null.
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
