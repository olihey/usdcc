#pragma once

// Outlines drawn as an "inverted hull" (docs/done/OUTLINE_HULLS.md): a slightly bigger copy of a
// model, turned inside out, of which a viewer that culls back faces shows only the rim. Finds
// them by their shape, and takes them out of a stage. Qt-free. Undo is the caller's.

#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace usdcc::usd {

// The faces of one mesh that are outline.
struct OutlineHull {
    PXR_NS::SdfPath mesh;
    std::vector<int> faces;  // sorted, each once
    bool whole = false;      // every face of the mesh is
};

// The outlines of the active, loaded and defined meshes of `stage`, in its order, at the first
// time each mesh has. What is inside instances is left out. Changes nothing.
std::vector<OutlineHull> findOutlineHulls(const PXR_NS::UsdStagePtr& stage);

// What removeOutlineHulls() did.
struct OutlineRemoval {
    std::vector<PXR_NS::SdfPath> deactivated;                     // meshes that were all outline
    std::vector<std::pair<PXR_NS::SdfPath, std::size_t>> cut;     // meshes and how many faces went
    std::vector<std::pair<PXR_NS::SdfPath, std::string>> skipped;  // meshes left alone, and why: a sentence
    std::size_t instances = 0;                                    // instances, which weren't searched
};

// Takes the outlines findOutlineHulls() finds out of `stage`, on its edit target and in one
// change. A mesh that is all outline is deactivated. Another loses those faces, with their part
// of its primvars, normals, holes and subsets; its points stay, so that skinning, blend shapes
// and animated points still fit. A mesh that can't be edited is left alone.
OutlineRemoval removeOutlineHulls(const PXR_NS::UsdStagePtr& stage);

}  // namespace usdcc::usd
