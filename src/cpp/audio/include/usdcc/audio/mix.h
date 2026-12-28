#pragma once

// What sounds at a time (docs/in-progress/AUDIO.md §5.1), as plain arithmetic: from a list of
// tracks and a place in the playback to samples, with no device and no clock. Playback itself
// is `frameAfter()`'s (usdcc/usd/playback.h): whole frames, the last one included.

#include "usdcc/audio/place.h"
#include "usdcc/audio/sound.h"

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace usdcc::audio {

inline constexpr double kNoEnd = std::numeric_limits<double>::infinity();

// One sound of the stage: which file, and when. Times are time codes.
struct Track {
    std::shared_ptr<const Sound> sound;  // silent without one
    double start = 0.0;
    double end = kNoEnd;             // the file's end at the latest, unless it loops
    bool loops = false;              // over the whole file, until `end`
    double mediaOffset = 0.0;        // seconds into the file at which the first run begins
    bool mono = false;               // the mean of left and right, on both
    std::vector<float> gain{1.0f};   // one, or one per whole frame from `gainStart` on
    double gainStart = 0.0;
};

// What `frameAfter()` takes, as plain numbers.
struct Timeline {
    double startTime = 0.0;  // the frame playback started on
    double timeCodesPerSecond = 24.0;
    double firstFrame = 0.0, lastFrame = 0.0;  // whole frames, both played
    bool loops = true;
};

// The time code `sample` samples after playback started: inside the frame that
// `frameAfter()` gives. Nothing once playback is over.
std::optional<double> timeAt(const Timeline& timeline, std::int64_t sample);

// Fills `stereo` (left, right, left, ...) with what sounds from `from` on, in samples after
// playback started: silence before 0 and after the end. Loud sounds together are clamped to
// -1..1. The same `from` and `places` always give the same samples. It allocates nothing and
// locks nothing, so a device's thread can call it.
void mix(std::span<const Track> tracks, const Timeline& timeline, std::int64_t from, std::span<float> stereo, const PlaceStep& places = {});

}  // namespace usdcc::audio
