#pragma once

// Prims dragged from one stage into another (docs/in-progress/CROSS_STAGE.md §3 to §6): what a drop
// of them would do and why it can't, the copy, the reference to the source's file with its
// placement, the arc on a prim that exists, the move, and the drop menu. Where a drop goes is
// file_drop.h's Target, as a file's is. Paste Special is here too, as it makes the same things from
// the clipboard.

#include "usdcc/core/export.h"
#include "usdcc/usd/file_drop.h"
#include "usdcc/usd/prim_clipboard.h"
#include "usdcc/usd/prim_copy.h"
#include "usdcc/usd/stage.h"

#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/stage.h>

#include <QPoint>
#include <QString>
#include <QStringList>
#include <Qt>

#include <functional>
#include <vector>

class QMenu;
class QMimeData;
class QWidget;

namespace usdcc::usd {

class StageManager;
class UndoManager;

namespace prim_drop {

// Prims dragged out of a stage, as the drag's data names them (§3).
struct Source {
    prim_clipboard::Origin origin;
    // The stage they are from, when it is open in this usdcc: as USD has it, and as the
    // stage manager given to sourceOf() has it.
    PXR_NS::UsdStageRefPtr usd;
    StageRefPtr stage;
    // The prims, none of them under another.
    std::vector<PXR_NS::SdfPath> paths;

    bool known() const { return origin.known(); }
    // "Chair", or "3 prims".
    USDCC_USD_UI_API QString named() const;
};
// The prims a drag or the clipboard holds, empty paths when it holds none. `stageManager`
// may be null: then `stage` stays empty.
USDCC_USD_UI_API Source sourceOf(const QMimeData* mime, const StageManager* stageManager);

// What a drop makes of them (§4).
enum class Kind {
    Copy,
    CopyFlattened,
    Reference,      // a new prim with a reference to the source's file and prim (§5)
    Payload,
    ReferenceOnto,  // the arc on the prim dropped on, no new prim
    PayloadOnto,
    Move,           // a copy, and the prims deleted in the source
};

// What the keys held at a drop mean (§6.2): Ctrl+Shift, or Alt+Cmd on macOS, a reference,
// Alt alone the menu, anything else a copy. All the keys are compared, as Alt is in both.
enum class Keys {
    Copy,
    Reference,
    Menu,
};
USDCC_USD_UI_API Keys keysFor(Qt::KeyboardModifiers modifiers);

// The setting's placement (§8.1), `Outliner/placeFromOtherStage`: where it stood, unless
// the setting says otherwise.
USDCC_USD_UI_API prim_copy::Place defaultPlace();

using Target = file_drop::Target;

// What a reference needs of its source first (§5.2).
enum class Save {
    None,
    SaveAs,  // it was never saved
    Save,    // it has unsaved changes
};

struct Plan {
    QString refusal;  // why not, empty when it can be done
    QString note;     // what it will do: "Copy "Chair" from set.usda → /World/Props, where it stood"
    Save save = Save::None;
    bool ok() const { return refusal.isEmpty(); }
};
// What dropping `source` there as `kind` would do. `onto` is the prim dropped on, for the
// two kinds that add to it. A target with a point (a viewport) places at the point,
// whatever `place` says.
USDCC_USD_UI_API Plan plan(const Source& source, const StageRefPtr& stage, const Target& target, Kind kind,
                           prim_copy::Place place, const PXR_NS::SdfPath& onto = {});

// What a drop with these keys held would do (§6.2): a copy, a reference, or for Alt the
// menu, whose note says that it comes.
USDCC_USD_UI_API Plan planFor(const Source& source, const StageRefPtr& stage, const Target& target, Qt::KeyboardModifiers modifiers,
                              const PXR_NS::SdfPath& onto = {});

struct Dropped {
    QString error;                        // empty when it worked; then nothing changed
    std::vector<PXR_NS::SdfPath> prims;   // the new prims, or the one prim added to
    QStringList notes;                    // one line each: a prim that couldn't be placed, ...
    QString moved;                        // for a move: "Moved Chair to shot_020.usda"
    bool ok() const { return error.isEmpty(); }
};
// Does it: one undo step on the stage, with the new prims selected and the stage current
// (§9). A move is that and a "Cut Chair" step on the source's stack. A reference to a
// source that must be saved first is refused here: saveSource() saves it.
USDCC_USD_UI_API Dropped drop(StageManager& stageManager, UndoManager& undo, const Source& source, const StageRefPtr& stage,
                              const Target& target, Kind kind, prim_copy::Place place, const PXR_NS::SdfPath& onto = {});

// Saves the source as `save` says: its unsaved layers, or the whole stage as `file`, which
// puts another stage in its place. `source` then names the stage to go on with. False,
// with `error` set, when it couldn't.
USDCC_USD_UI_API bool saveSource(StageManager& stageManager, Source* source, Save save, const QString& file, QString* error);

// The same as drop(), for a user: §5.2's question before a reference to a source that isn't
// saved, and a notification for what went wrong, what was noted, and a move.
USDCC_USD_UI_API void dropInteractively(StageManager& stageManager, UndoManager& undo, Source source, const StageRefPtr& stage,
                                        const Target& target, Kind kind, prim_copy::Place place, const PXR_NS::SdfPath& onto,
                                        QWidget* parent);

// What a drop with these keys held does, for a user: the menu at `globalPos` for Alt, else
// dropInteractively() with the setting's placement.
USDCC_USD_UI_API void dropWithKeys(StageManager& stageManager, UndoManager& undo, const Source& source, const StageRefPtr& stage,
                                   const Target& target, Qt::KeyboardModifiers modifiers, const PXR_NS::SdfPath& onto,
                                   const QPoint& globalPos, QWidget* parent);

// One entry of the drop menu (§6.3).
struct Choice {
    Kind kind = Kind::Copy;
    QString label;
    QString tip;        // why it's disabled, or what to know of it
    bool enabled = true;
    bool plain = false;      // what the drop does without the menu: shown in bold
    bool separated = false;  // a separator goes before it
};
struct Choices {
    QString title;  // "Drop "Chair" from set.usda on /World/Props"
    std::vector<Choice> entries;
    bool places = false;  // whether the three placements are offered: not at a point
};
USDCC_USD_UI_API Choices choices(const Source& source, const StageRefPtr& stage, const Target& target, const PXR_NS::SdfPath& onto,
                                 prim_copy::Place place);
// The menu itself, popped up at `globalPos`. Choosing a placement leaves it open and
// changes this drop only.
USDCC_USD_UI_API void showMenu(StageManager& stageManager, UndoManager& undo, const Source& source, const StageRefPtr& stage,
                               const Target& target, const PXR_NS::SdfPath& onto, const QPoint& globalPos, QWidget* parent);

// Edit > Paste Special (§6.1), on the clipboard's prims: Paste Flattened, Paste as
// Reference, Paste as Payload, and Place, whose choice the next entry pastes with. Each
// goes where Paste goes for the selection of the stage `stage` returns.
enum class Special {
    Flattened,
    Reference,
    Payload,
};
// Why it can't, empty when it can.
USDCC_USD_UI_API QString whyNotPasteSpecial(Special special, const StageManager& stageManager, const StageRefPtr& stage);
USDCC_USD_UI_API Dropped pasteSpecial(Special special, StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage,
                                      prim_copy::Place place);
USDCC_USD_UI_API void addPasteSpecialMenu(QMenu* menu, UndoManager* undo, StageManager* stageManager,
                                          std::function<StageRefPtr()> stage, QWidget* dialogParent);

}  // namespace prim_drop
}  // namespace usdcc::usd
