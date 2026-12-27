#pragma once

// Files dragged from the file manager onto a stage (docs/done/FILE_DROP.md): a USD file gets
// a reference, any other format an import reads goes through mesh_import first, and a sound
// becomes a `SpatialAudio` (docs/in-progress/AUDIO.md §3.2). Where it
// lands decides what it means, so there is no dialog: the Outliner and the viewport say
// where, this says what, and does it as one undo step.

#include "usdcc/core/export.h"
#include "usdcc/usd/mesh_import_actions.h"
#include "usdcc/usd/stage.h"

#include <pxr/base/gf/ray.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/path.h>

#include <QPoint>
#include <QString>
#include <QStringList>
#include <qnamespace.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

class QMenu;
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
    // The frame a sound starts at, in the stage's time codes; none is the one shown. A sound
    // is heard from `point` when there is one, and otherwise as it is in the file.
    std::optional<double> time;
};

// What happens to one file.
struct File {
    enum class Kind {
        Reference,  // a USD file: an arc to it
        Convert,    // written as .usdc beside the stage, and that referenced
        Live,       // another format, referenced through its plugin
        Copy,       // its prims built in the edit target
        Sound,      // a `SpatialAudio` that plays it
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

// How a file other than a USD file comes in.
enum class Way {
    Settings,  // as Settings > Import says, live where there's no folder to convert into
    Import,    // converted, or copied in when the settings say so
    Live,      // referenced as it is, through its plugin
};

// Reads nothing but the stage and the file names, so it's quick enough for a drag's hover.
// Shift makes each arc a payload (§4). A file other than a USD file or a sound follows `way`. With
// Alt held the drop opens the menu (§5): the note says so, and only files that nothing
// reads are refused, as each of the menu's entries says for itself why it can't apply.
USDCC_USD_UI_API Plan plan(const StageRefPtr& stage, const std::vector<std::string>& files, const Target& target,
                           Qt::KeyboardModifiers modifiers, Way way = Way::Settings);

// Whether one of `files` is a sound, by its name.
USDCC_USD_UI_API bool hasSound(const std::vector<std::string>& files);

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
                              Qt::KeyboardModifiers modifiers, Way way = Way::Settings);

// The same with the conversions off the UI thread, and a notification that says what came
// in and what didn't. Does nothing for a refused drop, or while an import runs.
USDCC_USD_UI_API void dropInteractively(StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage,
                                        const std::vector<std::string>& files, const Target& target,
                                        Qt::KeyboardModifiers modifiers, QWidget* parent, Way way = Way::Settings);

// Arcs to dropped files on a prim that exists (§5.1): what the menu's "to Chair" entries
// and a drop onto the Attribute Editor's Composition section do.
//
// What a file's arc points at. A USD file is opened to see: its default prim, else its
// first root prim, which the arc then names. Another format isn't opened, and is taken to
// have a default prim, as the plugins give one.
struct ArcSource {
    std::string file;
    PXR_NS::SdfPath prim;    // empty: the file's default prim
    PXR_NS::TfToken type;    // the type of the prim the arc points at, when the file was opened
    QString problem;         // why no arc can point into it
};
USDCC_USD_UI_API ArcSource arcSource(const std::string& file);
// Why no arc to `files` can be added to the prim at `onto`, empty when one can.
USDCC_USD_UI_API QString whyNotAddArcs(const StageRefPtr& stage, const PXR_NS::SdfPath& onto,
                                       const std::vector<std::string>& files);
// What a reference would do to the prim's type, when the file's prim has another one: which
// of the two wins. Empty when they agree, or one has none.
USDCC_USD_UI_API QString typeClash(const StageRefPtr& stage, const PXR_NS::SdfPath& onto, const ArcSource& source);
// Adds a reference to each file, or a payload, among the prim's prepended entries, as the
// Composition section's + does: one undo step, "Add Reference to Chair". The path
// is relative to the edit target's layer where it can be. Returns how many were added;
// `notes` gets a line for each file that says more ("chair.usda: as /First").
USDCC_USD_UI_API int addArcs(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& onto,
                             const std::vector<std::string>& files, bool payload, QStringList* notes = nullptr);

// The drop menu (§5): every way the dropped files can come in.
struct Choice {
    enum class Kind {
        ReferenceChild,  // the plain drop
        PayloadChild,    // the drop with Shift
        ImportChild,     // another format, converted
        LiveChild,       // another format, referenced as it is
        ReferenceOnto,   // an arc on the prim dropped onto
        PayloadOnto,
        Sublayer,        // of the root layer, as its strongest
        Open,            // as a stage of its own
        SoundChild,      // the plain drop of sounds alone
    };
    Kind kind = Kind::ReferenceChild;
    QString label;
    QString tip;           // why it can't apply, or what it warns of
    bool enabled = true;
    bool plain = false;    // what the drop does without the key: shown bold
    bool separated = false;  // a separator comes before it
};
struct Choices {
    QString title;  // Drop "chair.usd" on /World/Chair
    std::vector<Choice> entries;
};
// `onto` is the prim the files were dropped on, empty for a drop between rows, on the
// empty space, or in a viewport with nothing under the cursor.
USDCC_USD_UI_API Choices choices(const StageRefPtr& stage, const std::vector<std::string>& files, const Target& target,
                                 const PXR_NS::SdfPath& onto);
// Does what the entry of `kind` says. Conversions run off the UI thread, and a
// notification says what came of it.
USDCC_USD_UI_API void choose(StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage,
                             const std::vector<std::string>& files, const Target& target, const PXR_NS::SdfPath& onto,
                             Choice::Kind kind, QWidget* parent);
// Fills `menu` with choices(): the title as a line that can't be chosen, then the entries.
USDCC_USD_UI_API void populateMenu(QMenu* menu, StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage,
                                   const std::vector<std::string>& files, const Target& target, const PXR_NS::SdfPath& onto,
                                   QWidget* parent);
// The menu as a popup at `globalPos`. One click and it's gone; Esc does nothing.
USDCC_USD_UI_API void showMenu(StageManager& stageManager, UndoManager& undo, const StageRefPtr& stage,
                               const std::vector<std::string>& files, const Target& target, const PXR_NS::SdfPath& onto,
                               const QPoint& globalPos, QWidget* parent);

// Puts the prim's origin on `world`, with a translate op ahead of the ops it has: the
// import's correction, and whatever a referenced file's own prim brings. Inside an undo
// step. False when the prim has no transform.
USDCC_USD_UI_API bool moveTo(const PXR_NS::UsdPrim& prim, const PXR_NS::GfVec3d& world, const PXR_NS::UsdTimeCode& time);

// Dropped files opened as stages, as File > Open Stage does (§2): what a viewport with no
// stage and the main window do with them. Why none of `files` can be opened, empty when one
// can; what the drop will do, for a note; and the opening itself, which returns how many
// it asked for.
USDCC_USD_UI_API QString whyNotOpen(const std::vector<std::string>& files);
USDCC_USD_UI_API QString openNote(const std::vector<std::string>& files);
USDCC_USD_UI_API int openFiles(const std::vector<std::string>& files);

// Makes `widget` take files dragged onto it, as a copy, whatever the drag offers (§6).
// `whyNot` says why these files can't be dropped there with these keys, which shows as a
// tooltip at the cursor, or nothing when they can; `dropped` is the drop. A drag that
// carries no files is left to the widget. The filter is the widget's child.
struct WidgetDrop {
    std::function<QString(const std::vector<std::string>& files, Qt::KeyboardModifiers modifiers)> whyNot;
    std::function<void(const std::vector<std::string>& files, Qt::KeyboardModifiers modifiers)> dropped;
};
USDCC_USD_UI_API void acceptFiles(QWidget* widget, WidgetDrop handler);

// The same for any drag `takes` says yes to, as prims of another stage
// (docs/in-progress/CROSS_STAGE.md §6.2): answered as a copy where the drag offers one, else as
// what it proposes. The handlers read what they need of the data at once: it's gone afterwards.
struct MimeDrop {
    std::function<bool(const QMimeData* mime)> takes;
    std::function<QString(const QMimeData* mime, Qt::KeyboardModifiers modifiers)> whyNot;
    std::function<void(const QMimeData* mime, Qt::KeyboardModifiers modifiers)> dropped;
};
USDCC_USD_UI_API void acceptDrops(QWidget* widget, MimeDrop handler);

}  // namespace file_drop
}  // namespace usdcc::usd
