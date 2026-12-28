#include "sound_file.h"

#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/resolverContextBinder.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/metrics.h>

#include <span>
#include <utility>

namespace usdcc::usd {

ReadSound readSound(const std::string& file, const PXR_NS::ArResolverContext& context) {
    const PXR_NS::ArResolverContextBinder binder(context);
    PXR_NS::ArResolver& resolver = PXR_NS::ArGetResolver();
    ReadSound read;
    const std::shared_ptr<PXR_NS::ArAsset> asset = resolver.OpenAsset(PXR_NS::ArResolvedPath(file));
    const std::shared_ptr<const char> bytes = asset ? asset->GetBuffer() : nullptr;
    if (!bytes) {
        read.problem = "The file can't be read.";
        return read;
    }
    read.sound = audio::decode(std::as_bytes(std::span(bytes.get(), asset->GetSize())), resolver.GetExtension(file), read.problem);
    return read;
}

audio::Track trackToMix(const AudioTrack& track, double gainStart, std::shared_ptr<const audio::Sound> sound) {
    audio::Track mixed;
    mixed.sound = std::move(sound);
    mixed.start = track.start;
    mixed.end = track.end.value_or(audio::kNoEnd);
    mixed.loops = track.loops;
    mixed.mediaOffset = track.mediaOffset;
    mixed.mono = track.spatial;
    mixed.gain.assign(track.gain.begin(), track.gain.end());
    mixed.gainStart = gainStart;
    return mixed;
}

audio::Place placeOf(const PXR_NS::UsdPrim& prim, PXR_NS::UsdGeomXformCache& places, const PXR_NS::GfMatrix4d& toCamera) {
    if (!prim) return {};
    const PXR_NS::GfVec3d at = toCamera.Transform(places.GetLocalToWorldTransform(prim).ExtractTranslation()) *
                               PXR_NS::UsdGeomGetStageMetersPerUnit(prim.GetStage());
    return audio::placeAt(at[0], at[1], at[2]);
}

}  // namespace usdcc::usd
