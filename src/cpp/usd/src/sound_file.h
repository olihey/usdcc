#pragma once

// From a stage's sound to one that can be mixed: what playing it and writing it to a file share.

#include "usdcc/audio/mix.h"
#include "usdcc/audio/sound.h"
#include "usdcc/usd/audio_tracks.h"

#include <pxr/usd/ar/resolverContext.h>

#include <memory>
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

}  // namespace usdcc::usd
