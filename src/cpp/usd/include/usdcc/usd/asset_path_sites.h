#pragma once

// Where an asset path is written, and rewriting it there (docs/done/ASSET_PATH_ACTIONS.md §5.6):
// what a command's replace_path() does, such as pinning a path to a revision. A path is
// changed in the spec that has it, in whichever of the stage's own layers that is, keeping
// everything else about the entry: its place in its list, its prim path, its offset. No Qt;
// undo is the caller's (UndoManager::applyAcrossLayers over siteLayers()).

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/stage.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::usd {

// One place one asset path is written.
struct AssetPathSite {
    enum class Kind {
        Sublayer,   // an entry of the layer's sublayers
        Reference,  // an entry of a prim spec's references
        Payload,    // an entry of a prim spec's payloads
        Value       // an asset or asset[] attribute: its default, time samples and elements
    };
    Kind kind = Kind::Value;
    std::string layer;      // the identifier of the layer it's written in
    PXR_NS::SdfPath path;   // the prim spec (possibly in a variant: /V{v=x}), the attribute spec; empty for a sublayer
    std::string assetPath;  // as written: "../Crate/Crate.usd@approved"

    bool operator==(const AssetPathSite& other) const;
};

// Every place `layer` writes an asset path, in the order of its specs. A path written several
// times in one entry (an attribute's samples, the same file twice in one list) is one site.
// Internal references and payloads (no file) aren't sites.
std::vector<AssetPathSite> assetPathSites(const PXR_NS::SdfLayerHandle& layer);

// The sites of the layers `stage` itself is made of: its session layer and its root layer
// stack. A path written in a file the stage references or loads is in another layer stack,
// and isn't one of them (whyNotRewritable()).
std::vector<AssetPathSite> stageAssetPathSites(const PXR_NS::UsdStageRefPtr& stage);

// Whether `site`'s layer still writes its path there, whichever layer stack it's in.
bool siteWritesPath(const AssetPathSite& site);

// Why `site` can't be rewritten from `stage`, for a greyed-out command's tooltip, or nothing:
// its layer isn't one of the stage's own (written inside a referenced file); can't be edited;
// or no longer writes that path there.
std::optional<std::string> whyNotRewritable(const PXR_NS::UsdStageRefPtr& stage, const AssetPathSite& site);

// Writes `newPath` in place of `site.assetPath` at `site`, everywhere the site has it. False,
// with nothing changed, when whyNotRewritable() gives a reason or `newPath` is empty.
bool rewriteAssetPath(const PXR_NS::UsdStageRefPtr& stage, const AssetPathSite& site, const std::string& newPath);

struct AssetPathRewrite {
    int changed = 0;  // sites written
    std::vector<std::pair<AssetPathSite, std::string>> refused;  // and why
};

// rewriteAssetPath() for each of `sites`, with what `rewrite` makes of its path; a site
// `rewrite` leaves as it is, or makes empty, is skipped. The ones refused are listed and the
// others still written: a caller that wants all or none checks whyNotRewritable() first.
AssetPathRewrite rewriteAssetPaths(const PXR_NS::UsdStageRefPtr& stage, const std::vector<AssetPathSite>& sites,
                                   const std::function<std::string(const std::string&)>& rewrite);

// The layers `sites` are written in, each once: what an undo step has to record.
std::vector<PXR_NS::SdfLayerHandle> siteLayers(const std::vector<AssetPathSite>& sites);

}  // namespace usdcc::usd
