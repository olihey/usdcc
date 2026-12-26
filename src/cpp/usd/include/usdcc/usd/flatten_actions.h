#pragma once

// Make Local, Flatten Variant Set and Export Flattened (docs/in-progress/COPY_AND_FLATTEN.md §5.1
// and §6): a reference or payload replaced by what it brings in, one variant set baked at its
// selection, and the stage written as one layer that needs no other.

#include "usdcc/core/export.h"
#include "usdcc/usd/composition_arcs.h"
#include "usdcc/usd/stage.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/path.h>

#include <QString>

#include <functional>
#include <string>

class QAction;
class QMenu;
class QObject;
class QWidget;

namespace usdcc::usd {

class UndoManager;

namespace flatten_actions {

// The class that holds what Make Local writes, a root prim of the edit target's layer: nothing
// under it is drawn at its own path.
USDCC_USD_UI_API extern const char* const kLocalScope;

// --- Make Local ---------------------------------------------------------------------------

struct LocalOptions {
    // The variant sets the file brings stay switchable; otherwise they're baked at what
    // the prim selects.
    bool keepVariants = false;
    // As variant_flatten::Options::progress.
    std::function<bool(int done, int total)> progress;
};

// What a reference or payload brings in, composed on its own.
struct LocalContent {
    PXR_NS::SdfLayerRefPtr layer;  // in memory; null when there is none
    PXR_NS::SdfPath prim;          // where it is in `layer`
    QString error;
    bool cancelled = false;
    int prims = 0;
    qint64 bytes = 0;         // as USDA text
    int variantSets = 0;      // kept switchable
    int plainInstances = 0;   // instances that became plain prims
    bool ok() const { return layer && error.isEmpty() && !cancelled; }
};

// Why `arc` of the prim at `path` can't be made local, empty when it can.
USDCC_USD_UI_API QString whyNotMakeLocal(const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc);

// How many prims with variant sets `arc` brings in: what the question about keeping them
// is asked for.
USDCC_USD_UI_API int variantPrimsBroughtIn(const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc);

// What `arc` brings in, with the variants the prim and those below it select, its time in
// the edit target layer's, and its asset paths written for that layer. The arc's own
// layer offset isn't in it: the arc keeps it.
USDCC_USD_UI_API LocalContent localContent(const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc,
                                           const LocalOptions& options = {});

// Writes `content` as a prim under kLocalScope in the edit target and points the arc
// at it, as one undo step: an internal reference or payload in the arc's place, so what
// was stronger or weaker than the file still is, and a payload still loads and unloads.
// `localPrim` gets that prim's path.
USDCC_USD_UI_API bool makeLocal(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc,
                                const LocalContent& content, PXR_NS::SdfPath* localPrim = nullptr);

// The same, asking first: whether to keep the variant sets when the file brings any, and
// then with the size of what is written. False when it's refused or cancelled.
USDCC_USD_UI_API bool makeLocalAsking(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path, const ArcInfo& arc,
                                      QWidget* dialogParent);

// "Make Local..." for a reference or payload to a file, nothing for another arc. Disabled,
// with why as its tooltip, for one that can't be. It runs once the menu has closed.
USDCC_USD_UI_API QAction* addMakeLocalEntry(QMenu* menu, QObject* context, UndoManager* undo, const StageRefPtr& stage,
                                            const PXR_NS::SdfPath& path, const ArcInfo& arc, QWidget* dialogParent);

// --- Flatten Variant Set ------------------------------------------------------------------

// Why the set `set` of the prim at `path` can't be flattened, empty when it can: the set
// has to be written in the edit target's layer, and nowhere else.
USDCC_USD_UI_API QString whyNotFlattenVariantSet(const StageRefPtr& stage, const PXR_NS::SdfPath& path, const std::string& set);

// Bakes the set at its selection, as one undo step: what the selected variant says goes
// into the prim wherever it is what shows, the set and its other variants go. A value
// that something stronger than the variant sets isn't written, so the stage shows the
// same. A set nested in the variant becomes a set of the prim.
USDCC_USD_UI_API bool flattenVariantSet(UndoManager& undo, const StageRefPtr& stage, const PXR_NS::SdfPath& path,
                                        const std::string& set);

// "Flatten Variant Set", disabled with why as its tooltip when it can't be.
USDCC_USD_UI_API QAction* addFlattenVariantSetEntry(QMenu* menu, QObject* context, UndoManager* undo, const StageRefPtr& stage,
                                                    const PXR_NS::SdfPath& path, const std::string& set);

// --- Export Flattened ---------------------------------------------------------------------

struct ExportOptions {
    bool keepVariants = true;
    std::function<bool(int done, int total)> progress;
};

struct Exported {
    QString error;  // empty when it's written
    bool cancelled = false;
    qint64 bytes = 0;  // the file's size; 0 for one on a server
    int variantSets = 0;
    int bakedSets = 0;
    int unselectedSets = 0;
    int plainInstances = 0;
    bool ok() const { return error.isEmpty() && !cancelled; }
    // One line each for what a user should know about the file.
    QString summary() const;
};

// Writes the stage as it shows into `file`, one layer that needs no other layer, its
// variant sets still switchable or baked. The stage stays as it is.
USDCC_USD_UI_API Exported exportFlattened(const StageRefPtr& stage, const QString& file, const ExportOptions& options = {});

// How many prims of the stage have variant sets.
USDCC_USD_UI_API int variantPrims(const StageRefPtr& stage);

// Asks for the file, and whether to keep the variant sets when there are any, then writes
// it with a progress dialog and says what was written.
USDCC_USD_UI_API bool exportFlattenedInteractively(const StageRefPtr& stage, QWidget* parent);

}  // namespace flatten_actions
}  // namespace usdcc::usd
