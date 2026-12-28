#pragma once

// From a stage's sound to one that can be mixed: what playing it and writing it to a file share.

#include "usdcc/audio/mix.h"
#include "usdcc/audio/sound.h"
#include "usdcc/usd/audio_tracks.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/usd/ar/resolverContext.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usdGeom/xformCache.h>

#include <memory>
#include <optional>
#include <string>

namespace usdcc::usd {

struct ReadSound {
    std::shared_ptr<const audio::Sound> sound;
    std::string problem;  // why there is none, in words for the user
};

// Reads and decodes `file`, a resolved path. For a worker: a server can take its time.
ReadSound readSound(const std::string& file, const PXR_NS::ArResolverContext& context);

// `track` with its file read. The first of its gains is for the frame `gainStart`.
audio::Track trackToMix(const AudioTrack& track, double gainStart, std::shared_ptr<const audio::Sound> sound);

// Where the sound at `prim` is heard from by who looks through a camera, which `toCamera` leads to
// from the world. At the cache's time.
audio::Place placeOf(const PXR_NS::UsdPrim& prim, PXR_NS::UsdGeomXformCache& places, const PXR_NS::GfMatrix4d& toCamera);

}  // namespace usdcc::usd
