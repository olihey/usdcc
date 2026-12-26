#pragma once

// Flattening that keeps variant sets (docs/in-progress/COPY_AND_FLATTEN.md §6): a stage, or one
// prim of it, as one layer that needs no other, whose variant sets still switch.
// UsdStage::Flatten() bakes every set at its selection; this composes the prim once per variant and
// writes what the variants share into the prim and what each one changes into that variant.
//
// A property is never written both into the prim and into a variant, so what a variant says
// holds whatever was stronger or weaker than it before.
//
// A prim with several sets is composed once per combination of their variants, so the sets
// multiply: past Options::maxCompositions the sets still to come are baked at their
// selection.
//
// What isn't kept: an instance below a prim with variant sets becomes a plain prim, a
// variant set inside an instance is baked at its selection, and a payload is loaded or left
// out as the stage has it. A set with nothing selected shows, with nothing selected, only
// what its variants agree on: a value one of them changes is in the variants alone.

#include "usdcc/core/export.h"

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/stage.h>

#include <QString>

#include <functional>

namespace usdcc::usd::variant_flatten {

struct Options {
    // False: every set baked at its selection, as UsdStage::Flatten() does.
    bool keepVariants = true;
    // The most compositions made for variants; the sets found after that are baked.
    int maxCompositions = 4096;
    // Called before each composition with how many are done, of those known so far. False
    // cancels.
    std::function<bool(int done, int total)> progress;
};

struct Flattened {
    PXR_NS::SdfLayerRefPtr layer;  // in memory, its asset paths full ones; null when there is none
    QString error;
    bool cancelled = false;
    int variantSets = 0;     // kept switchable
    int compositions = 0;    // made for them
    int bakedSets = 0;       // left at their selection, as there were too many combinations
    int unselectedSets = 0;  // kept, with nothing selected
    int plainInstances = 0;  // instances that became plain prims
    bool ok() const { return layer && error.isEmpty() && !cancelled; }
};

// `stage` as it shows (its session layer, load rules and muted layers) in one layer.
USDCC_USD_UI_API Flattened flattenStage(const PXR_NS::UsdStageRefPtr& stage, const Options& options = {});

// The prim at `path` with everything under it, at that path in the layer, plain `over`s
// above it. An instance in it is a plain prim, so that the prim needs nothing beside it.
USDCC_USD_UI_API Flattened flattenPrim(const PXR_NS::UsdStageRefPtr& stage, const PXR_NS::SdfPath& path,
                                       const Options& options = {});

// Writes `layer`'s full asset paths for a file in `folder`: relative to it where the file
// they name is on disk, as they are otherwise.
USDCC_USD_UI_API void writeAssetPathsFor(const PXR_NS::SdfLayerRefPtr& layer, const QString& folder);

}  // namespace usdcc::usd::variant_flatten
