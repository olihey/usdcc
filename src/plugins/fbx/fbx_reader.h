#pragma once

// FBX into USD with ufbx (docs/in-progress/MESH_IMPORT.md §8.1): what UsdccFbxFileFormat reads and
// UsdccFbxPackageResolver serves the embedded images of.

#include <pxr/usd/sdf/layer.h>

#include <memory>
#include <string>
#include <vector>

namespace usdcc::fbx {

// `resolvedPath` (a file on disk, or what ArResolver opens) as a USD layer: the node
// hierarchy as Xforms, each mesh with its normals, UV sets, vertex colors and a GeomSubset
// per material, and UsdPreviewSurface materials from ufbx's PBR view of FBX's materials.
// Converted to Y-up, right-handed; the file's units are metersPerUnit. Null, with
// `error` set, when ufbx can't read it.
PXR_NS::SdfLayerRefPtr read(const std::string& resolvedPath, std::string* error);

// An image embedded in an FBX, by the name a layer read() wrote names it by
// ("<file>.fbx[<name>]").
struct EmbeddedImage {
    std::string name;
    std::shared_ptr<const char> bytes;
    size_t size = 0;
};
// The FBX's embedded images. Loaded without geometry or animation.
std::vector<EmbeddedImage> embeddedImages(const std::string& fbxPath);

}  // namespace usdcc::fbx
