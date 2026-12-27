#include "usdcc/usd/audio_tracks.h"

#include "usdcc/usd/playback.h"

#include <pxr/base/tf/token.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/timeCode.h>
#include <pxr/usd/usd/attributeQuery.h>
#include <pxr/usd/usd/primFlags.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdMedia/spatialAudio.h>
#include <pxr/usd/usdMedia/tokens.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace usdcc::usd {

using PXR_NS::SdfPath;
using PXR_NS::UsdAttribute;
using PXR_NS::UsdMediaSpatialAudio;
using PXR_NS::UsdMediaTokens;
using PXR_NS::UsdPrim;
using PXR_NS::UsdPrimRange;

namespace {

bool isSound(const UsdPrim& prim) { return prim.IsA<UsdMediaSpatialAudio>(); }

// Whether a prototype has a sound in it, at any depth. Each is looked through once.
class SoundingPrototypes {
public:
    bool contains(const UsdPrim& prototype) {
        const auto known = m_known.find(prototype.GetPath());
        if (known != m_known.end()) return known->second;
        const UsdPrimRange range(prototype);
        const bool sounds = std::any_of(range.begin(), range.end(), [this](const UsdPrim& prim) {
            return isSound(prim) || (prim.IsInstance() && contains(prim.GetPrototype()));
        });
        m_known.emplace(prototype.GetPath(), sounds);
        return sounds;
    }

private:
    std::map<SdfPath, bool> m_known;
};

// `value`, or `otherwise` for one that is infinite or not a number.
double finite(double value, double otherwise) { return std::isfinite(value) ? value : otherwise; }

double timeOf(const UsdAttribute& attribute) {
    PXR_NS::SdfTimeCode time;
    attribute.Get(&time);
    return finite(time.GetValue(), 0.0);
}

std::vector<double> gainOver(const UsdAttribute& attribute, const TimeRange& range) {
    const PXR_NS::UsdAttributeQuery query(attribute);
    const TimeRange frames = playbackFrames(range);
    const auto at = [&](double time) {
        double gain = 1.0;
        query.Get(&gain, time);
        return std::max(0.0, finite(gain, 0.0));
    };
    // At a frame and not at the default time, where a single time sample wouldn't count.
    if (!query.ValueMightBeTimeVarying()) return {at(frames.start)};
    const int count = static_cast<int>(std::min(frames.length() + 1.0, static_cast<double>(kMostGainFrames)));
    std::vector<double> gain;
    gain.reserve(static_cast<std::size_t>(count));
    for (int frame = 0; frame < count; ++frame) gain.push_back(at(frames.start + frame));
    return gain;
}

}  // namespace

std::vector<SdfPath> audioPrims(const PXR_NS::UsdStagePtr& stage, const SdfPath& under) {
    std::vector<SdfPath> found;
    if (!stage) return found;
    const UsdPrim root = under.IsEmpty() ? stage->GetPseudoRoot() : stage->GetPrimAtPath(under);
    if (!root || (!root.IsPseudoRoot() && !PXR_NS::UsdPrimDefaultPredicate(root))) return found;

    const auto collect = [&found](const UsdPrim& prim) {
        if (isSound(prim)) found.push_back(prim.GetPath());
    };
    if (root.IsInstanceProxy()) {
        for (const UsdPrim& prim : UsdPrimRange(root, PXR_NS::UsdTraverseInstanceProxies())) collect(prim);
        return found;
    }
    // A plain walk doesn't enter instances, and walking all of them would take as long as they
    // are many: only those whose prototype has a sound are entered.
    SoundingPrototypes prototypes;
    for (const UsdPrim& prim : UsdPrimRange(root)) {
        collect(prim);
        if (!prim.IsInstance() || !prototypes.contains(prim.GetPrototype())) continue;
        for (const UsdPrim& inside : UsdPrimRange(prim, PXR_NS::UsdTraverseInstanceProxies())) {
            if (inside != prim) collect(inside);
        }
    }
    return found;
}

std::optional<AudioTrack> audioTrack(const UsdPrim& prim, const TimeRange& range) {
    if (!prim || !isSound(prim)) return std::nullopt;
    const UsdMediaSpatialAudio audio(prim);
    PXR_NS::SdfAssetPath path;
    audio.GetFilePathAttr().Get(&path);
    if (path.GetAssetPath().empty()) return std::nullopt;

    AudioTrack track;
    track.prim = prim.GetPath();
    track.authoredPath = path.GetAssetPath();
    track.file = path.GetResolvedPath();

    PXR_NS::TfToken mode;
    audio.GetPlaybackModeAttr().Get(&mode);
    const bool fromStage = mode == UsdMediaTokens->loopFromStage;
    const bool toStage = fromStage || mode == UsdMediaTokens->loopFromStart;
    const bool toEnd = mode == UsdMediaTokens->onceFromStartToEnd || mode == UsdMediaTokens->loopFromStartToEnd;
    track.loops = toStage || mode == UsdMediaTokens->loopFromStartToEnd;
    const PXR_NS::UsdStagePtr stage = prim.GetStage();
    const TimeRange whole = hasAuthoredTimeRange(stage) ? stageTimeRange(stage) : ordered(range);
    track.start = fromStage ? whole.start : timeOf(audio.GetStartTimeAttr());
    if (toStage) {
        // The last frame lasts until the next one would begin.
        track.end = std::max(track.start, whole.end + 1.0);
    } else if (toEnd) {
        const TimeRange written = ordered({track.start, timeOf(audio.GetEndTimeAttr())});
        track.start = written.start;
        track.end = written.end;
    }

    audio.GetMediaOffsetAttr().Get(&track.mediaOffset);
    track.mediaOffset = finite(track.mediaOffset, 0.0);
    PXR_NS::TfToken aural;
    audio.GetAuralModeAttr().Get(&aural);
    track.spatial = aural != UsdMediaTokens->nonSpatial;
    track.gain = gainOver(audio.GetGainAttr(), range);
    return track;
}

}  // namespace usdcc::usd
