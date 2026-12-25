#pragma once

// Files dragged from the file manager onto a stage (docs/in-progress/FILE_DROP.md): a USD file gets
// a reference, any other format an import reads goes through mesh_import first. Where it
// lands decides what it means, so there is no dialog: the Outliner and the viewport say
// where, this says what, and does it as one undo step.

#include "usdcc/core/export.h"
#include "usdcc/usd/mesh_import_actions.h"
#include "usdcc/usd/stage.h"

#include <pxr/base/gf/ray.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/path.h>

#include <QString>
#include <qnamespace.h>

#include <optional>
#include <string>
#include <vector>

class QMimeData;
class QWidget;

namespace usdcc::usd {

class StageManager;
class UndoManager;

namespace file_drop {

// The local files a drag carries, in its order. Empty when it carries none.
USDCC_USD_UI_API std::vector<std::string> droppedFiles(const QMimeData* data);

// Where a drop goes.
struct Target {
    PXR_NS::SdfPath parent;  // the new prims' parent
    // Before this row of the parent's children, as the Outliner's drop gives it; -1 is
    // after them.
    int row = -1;
    // A viewport's drop (§3.2): the world point the first prim goes to, and the direction
    // the next ones step along, each by the extent of the one before.
    std::optional<PXR_NS::GfVec3d> point;
    PXR_NS::GfVec3d step{1.0, 0.0, 0.0};
};

// What happens to one file.
struct File {
    enum class Kind {
        Reference,  // a USD file: an arc to it
        Convert,    // written as .usdc beside the stage, and that referenced
        Live,       // another format, referenced through its plugin
        Copy,       // its prims built in the edit target
        Refused,    // nothing reads it, or it has a meaning only elsewhere (an image)
    };
    std::string path;
    Kind kind = Kind::Refused;
    QString why;         // Refused: why
    std::string folder;  // Convert and Copy: where its files go
};

// What a drop of files would do.
struct Plan {
    std::vector<File> files;
    mesh_import::Options options;  // the settings' defaults, a payload with Shift held
    QString refusal;               // why nothing can be dropped there, for the note
    QString note;                  // what the drop does, when it isn't refused
    bool ok() const { return refusal.isEmpty(); }
};

// Reads nothing but the stage and the file names, so it's quick enough for a drag's hover.
// Shift makes each arc a payload (§4). A file other than a USD file follows the import
// settings' mode, and is referenced live when the stage has no folder to convert into.
USDCC_USD_UI_API Plan plan(const StageRefPtr& stage, const std::vector<std::string>& files, const Target& target,
                           Qt::KeyboardModifiers modifiers);

// The viewport's parent (§3.1): the stage's default prim, else the root. In variant edit
// mode the default prim when the variant reaches it, else the prim whose variant it is.
// `problem` says why not, when nothing can be made there.
USDCC_USD_UI_API PXR_NS::SdfPath viewportParent(const StageRefPtr& stage, QString* problem = nullptr);

// The viewport's point (§3.2): the surface hit, else where `ray` meets the ground plane
// through the origin for `upAxis`, else the origin.
USDCC_USD_UI_API PXR_NS::GfVec3d dropPoint(const std::optional<PXR_NS::GfVec3d>& hit, const PXR_NS::GfRay& ray,
                                           const PXR_NS::TfToken& upAxis);

// Where a drop onto a viewport goes: under viewportParent(), at dropPoint() for the stage's
// up axis, the next files stepping along `right`, the view's right axis.
USDCC_USD_UI_API Target viewportTarget(const StageRefPtr& stage, const std::optional<PXR_NS::GfVec3d>& hit,
                                       const PXR_NS::GfRay& ray, const PXR_NS::GfVec3d& right, QString* problem = nullptr);

struct Dropped {
    std::vector<std::string> sources;             // every file of the drop
    std::vector<mesh_import::Imported> results;   // one for each
    std::vector<PXR_NS::SdfPath> prims;           // the new prims
};

// The drop itself, converting here: for a test or a script. One undo step, the new prims
// at the target's row and point, selected, and the stage made the current one. A file that
// can't be read is a failed result, and the others still go in.
USDCC_USD_UI_API Dropped drop(StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage,
                              const std::vector<std::string>& files, const Target& target,
                              Qt::KeyboardModifiers modifiers);

// The same with the conversions off the UI thread, and a notification that says what came
// in and what didn't. Does nothing for a refused drop, or while an import runs.
USDCC_USD_UI_API void dropInteractively(StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage,
                                        const std::vector<std::string>& files, const Target& target,
                                        Qt::KeyboardModifiers modifiers, QWidget* parent);

}  // namespace file_drop
}  // namespace usdcc::usd
