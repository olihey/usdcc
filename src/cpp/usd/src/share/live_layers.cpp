#include "usdcc/usd/share/live_layers.h"

#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/usd/prim.h>

#include <QCoreApplication>

#include <algorithm>
#include <map>
#include <vector>

using namespace PXR_NS;

namespace usdcc::usd::share {

namespace {

std::map<const UsdStage*, SdfLayerHandle>& registry() {
    static std::map<const UsdStage*, SdfLayerHandle> layers;
    return layers;
}

std::vector<SdfLayerHandle>& sharedEdits() {
    static std::vector<SdfLayerHandle> layers;
    return layers;
}

QString tr(const char* text) { return QCoreApplication::translate("usdcc::usd::share", text); }

}  // namespace

void registerLiveLayer(const UsdStageRefPtr& stage, const SdfLayerHandle& live) {
    if (stage) registry()[get_pointer(stage)] = live;
    // It stays one after the share, for as long as anything holds it (a member's kept copy).
    std::vector<SdfLayerHandle>& all = sharedEdits();
    all.erase(std::remove_if(all.begin(), all.end(), [](const SdfLayerHandle& l) { return !l; }), all.end());
    if (live && std::find(all.begin(), all.end(), live) == all.end()) all.push_back(live);
}

bool isSharedEditsLayer(const SdfLayerHandle& layer) {
    if (!layer) return false;
    const std::vector<SdfLayerHandle>& all = sharedEdits();
    return std::find(all.begin(), all.end(), layer) != all.end();
}

void unregisterLiveLayer(const UsdStageRefPtr& stage) {
    if (stage) registry().erase(get_pointer(stage));
}

SdfLayerHandle liveLayerOf(const UsdStageRefPtr& stage) {
    if (!stage) return {};
    const auto it = registry().find(get_pointer(stage));
    return it == registry().end() ? SdfLayerHandle() : it->second;
}

bool movesAllowed(const UsdStageRefPtr& stage, const PrimMoves& moves, QString* why) {
    const SdfLayerHandle live = liveLayerOf(stage);
    if (!live) return true;
    for (const auto& [from, to] : moves) {
        const UsdPrim prim = stage->GetPrimAtPath(from);
        if (!prim) continue;
        for (const SdfPrimSpecHandle& spec : prim.GetPrimStack()) {
            if (spec->GetLayer() != live) {
                if (why) {
                    *why = tr("%1 comes from %2, below the shared stage's live layer. While the stage is shared, "
                              "only prims made in it can be renamed or moved.")
                               .arg(QString::fromStdString(from.GetString()),
                                    QString::fromStdString(spec->GetLayer()->GetDisplayName()));
                }
                return false;
            }
        }
    }
    return true;
}

}  // namespace usdcc::usd::share
