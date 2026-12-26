#pragma once

#include "usdcc/usd/asset_path_actions.h"
#include "usdcc/usd/composition_arcs.h"

#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>

#include <string>
#include <utility>
#include <vector>

namespace usdcc::usd {

// One external file a stage uses, with everything that uses it
// (docs/in-progress/COMPOSITION_ARCS.md §7).
struct Dependency {
    enum Kind : unsigned {
        Sublayer = 1,
        Reference = 2,
        Payload = 4,
        Asset = 8
    };
    unsigned kinds = 0;  // a file can be both referenced and a payload

    // As first authored ("./props/chair.usd"); the file it resolves to, or
    // where it was looked for when it's missing (absolute, anchored to the
    // layer that names it).
    std::string assetPath;
    std::string resolvedPath;
    std::string origin;      // the server it comes from; empty for a local file
    bool missing = false;
    bool resolving = false;  // a server hasn't answered yet

    // The prims whose references, payloads or asset attributes name it,
    // sorted; those of its payloads the stage hasn't loaded.
    std::vector<PXR_NS::SdfPath> prims;
    std::vector<PXR_NS::SdfPath> unloaded;
    // The layers that author it (identifiers, sorted): for a sublayer its
    // parents, for the rest where the arc or value is written.
    std::vector<std::string> layers;
};

// Every file `stage` uses: the sublayers of every layer it uses, the files
// its prims reference or load as payloads (also those inside referenced
// files, and unloaded payloads, read from the specs as compositionArcs()
// does) and, with `assetAttributes`, the files asset-valued attributes name
// (default value, else the earliest sample). Files are told apart by where
// they resolve, so "./a.usd" and "../x/a.usd" naming the same file are one.
// Missing files first, then by file name. An instance's contents are counted
// once per prototype, under its first instance's paths.
std::vector<Dependency> stageDependencies(const PXR_NS::UsdStageRefPtr& stage, bool assetAttributes = false);

// The context of the commands on `file`'s row (docs/done/ASSET_PATH_ACTIONS.md §5.4): every place
// in its layers that writes it, of a kind the row counts, in whichever spelling ("./a.usd",
// "../x/a.usd"), told apart as stageDependencies() tells them. A row of asset attributes only
// shows with "Show Asset Attributes", so a value is a site only when the row has Asset.
AssetPathContext dependencyPathContext(const PXR_NS::UsdStageRefPtr& stage, const Dependency& file);

// The references (or, for `type`, the payloads) of `file`'s prims that name it, each with its
// prim, editable or not: what the row's Convert entries change
// (docs/COMPOSITION_ARCS.md §9). Told apart as stageDependencies() tells files apart.
std::vector<std::pair<PXR_NS::SdfPath, ArcInfo>> dependencyArcs(const PXR_NS::UsdStageRefPtr& stage, const Dependency& file,
                                                                ArcInfo::Type type);

// "Sublayer", "Reference, Payload", ...
std::string dependencyKindNames(unsigned kinds);

}  // namespace usdcc::usd
