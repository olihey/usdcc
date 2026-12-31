#pragma once

// Copying prims from one place to another, in a stage or between two
// (docs/in-progress/CROSS_STAGE.md §4.1 and §8, docs/in-progress/COPY_AND_FLATTEN.md §3): a
// snapshot of prims taken from a stage, and that snapshot copied under a prim of a stage as one
// undo step.

#include "usdcc/core/export.h"
#include "usdcc/usd/stage.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/layerOffset.h>
#include <pxr/usd/sdf/path.h>

#include <QString>

#include <string>
#include <vector>

namespace usdcc::usd {

class UndoManager;

namespace prim_copy {

// The two kinds of copy (docs/in-progress/CROSS_STAGE.md §4.1).
enum class Form {
    Authored,   // what the stage's layers say of the prims: references, payloads and variant sets stay
    Flattened,  // the prims as the stage composes them, needing no other layer
};

// Where a copied prim lands under its new parent (§8.1).
enum class Place {
    World,   // where it stood in the source
    Local,   // with its own transform, its parents' left behind
    Origin,  // its translation cleared
};

// What becomes of a relationship target or a connection to a prim that isn't copied.
enum class Outside {
    Keep,   // left as written: the target's prim of the same path, if it has one
    Clear,  // removed
};

// Prims taken out of a stage, in a layer of their own. It holds everything a later copy
// needs, so the source can change or close meanwhile.
struct Snapshot {
    QString error;  // empty when it worked
    // An anonymous layer with each prim at its root, the asset paths in it absolute. Its
    // upAxis, metersPerUnit and timeCodesPerSecond are the source's, and the rest of this
    // struct is in its customLayerData, so the layer's text alone is the snapshot.
    PXR_NS::SdfLayerRefPtr layer;
    Form form = Form::Authored;
    // The source's root layer identifier. A copy back into that stage leaves the companions
    // and materials where they are and points at those.
    std::string source;

    // The prims asked for: where each is in `layer`, and where it was in the source.
    std::vector<PXR_NS::SdfPath> roots;
    std::vector<PXR_NS::SdfPath> sourcePaths;
    // For each, its parent's transform to the world in the source at the frame shown, and
    // whether that is animated.
    std::vector<PXR_NS::GfMatrix4d> parentToWorld;
    std::vector<bool> parentAnimated;

    // What the arcs of the prims point at inside the source (a class they inherit, an
    // internal reference's target): copied with them, always.
    std::vector<PXR_NS::SdfPath> companions;
    std::vector<PXR_NS::SdfPath> companionSources;
    // The materials they're bound to that aren't among them: copied with them on request.
    std::vector<PXR_NS::SdfPath> materials;
    std::vector<PXR_NS::SdfPath> materialSources;
    // The other prims of the source their relationships and connections point at.
    std::vector<PXR_NS::SdfPath> outside;
    // The files its references and payloads name that the source itself doesn't find: a
    // copy takes them as they are.
    std::vector<std::string> missingFiles;

    PXR_NS::TfToken upAxis;
    double metersPerUnit = 0.01;
    double timeCodesPerSecond = 24.0;

    bool ok() const { return error.isEmpty() && layer; }
};

// Takes the prims at `paths`, each with everything under it. One under another of `paths`
// comes with that one. The session layer is left out in both forms.
//
// Form::Authored keeps the arcs written on the prims and below them, in whichever layer
// they are written. What reaches a prim through an arc above it (a prop inside a
// referenced set) is merged into the copy, as nothing above comes along.
USDCC_USD_UI_API Snapshot copySnapshot(const StageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& paths,
                                       Form form = Form::Authored);

// The snapshot as USDA text, for the clipboard, and that text as a snapshot again.
USDCC_USD_UI_API std::string snapshotText(const Snapshot& snapshot);
USDCC_USD_UI_API Snapshot snapshotFromText(const std::string& text);

struct Options {
    Place place = Place::World;
    Outside outside = Outside::Keep;
    // Also copies the snapshot's materials, beside the prims. Without it a binding to one is
    // an outside path, as `outside` says.
    bool copyMaterials = true;
    // Corrects the copied prims when the source's up axis or units differ from the stage's.
    bool fixUnits = true;
    // Refuses when a reference or payload of the copy names a file the source finds and the
    // stage doesn't.
    bool checkArcs = true;
    // The undo step's name. Empty: "Paste Chair", or "Paste 3 Prims".
    QString description;
};

struct Copied {
    QString error;  // empty when it worked; then nothing changed
    std::vector<PXR_NS::SdfPath> prims;       // the new prims, one for each of the snapshot's roots
    std::vector<PXR_NS::SdfPath> companions;  // what came along: companions, and materials if asked
    std::vector<PXR_NS::SdfPath> outside;     // the outside paths left in the copy (Outside::Keep)
    std::vector<QString> notes;               // one line each: a prim that couldn't be placed, ...
    bool ok() const { return error.isEmpty(); }
};

// Copies the snapshot's prims under `parent` in the stage's edit target, as one undo step.
// Each gets its own name, the next free one when it's taken ("Chair1"). Paths between the
// copied prims follow them, asset paths are written for the edit target's layer (relative
// to it where both are local files), and time samples are scaled when the two frame rates
// differ.
USDCC_USD_UI_API Copied copyPrims(UndoManager& undo, const StageRefPtr& stage, const Snapshot& snapshot,
                                  const PXR_NS::SdfPath& parent, const Options& options = {});

// Every time at or under `roots` taken from the source's time codes to the layer's: scaled by
// `rate`, the target's frame rate over the source's, then through `toLayer`, from the stage's
// time to the layer's. Time samples and splines move with both. A reference or payload keeps
// its scale, as USD itself evens out the frame rates of two layers, and has its offset moved.
void retime(const PXR_NS::SdfLayerHandle& layer, const std::vector<PXR_NS::SdfPath>& roots, double rate,
            const PXR_NS::SdfLayerOffset& toLayer);

}  // namespace prim_copy
}  // namespace usdcc::usd
