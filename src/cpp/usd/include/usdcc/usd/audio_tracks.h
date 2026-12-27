#pragma once

// A stage's sounds (docs/in-progress/AUDIO.md §2): which `SpatialAudio` prims sound, and when, from
// what they and the stage say. Paths and times only: nothing here opens a sound file. Qt-free.

#include "usdcc/usd/time_range.h"

#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>
#include <pxr/usd/usd/prim.h>

#include <optional>
#include <string>
#include <vector>

namespace usdcc::usd {

// One sound of a stage. Times are time codes of the stage: layer offsets are in them.
struct AudioTrack {
    PXR_NS::SdfPath prim;
    std::string authoredPath;    // as the layer has it, its variables filled in
    std::string file;            // resolved; empty when it doesn't
    double start = 0.0;          // where it begins
    std::optional<double> end;   // where it stops, never before `start`; none: the end of the file
    bool loops = false;          // starts again at the end of the file, until `end`
    double mediaOffset = 0.0;    // seconds into the file; for a loop, its first run only
    bool spatial = true;         // from the prim's place, rather than as it is in the file
    std::vector<double> gain;    // 0 or more: one, or one per whole frame of the range
};

// The frames a track's gain is read at, at most: 11 hours at 24 a second. Past them it stays as
// it is on the last one, so that a range written by mistake doesn't fill the memory.
inline constexpr int kMostGainFrames = 1'000'000;

// The prims that sound: every active, loaded and defined `SpatialAudio`, in the order of the
// stage. One inside an instance is there once for each instance, by the path it has in it. An
// invisible one is there too. With `under`, only that prim and what's below it.
std::vector<PXR_NS::SdfPath> audioPrims(const PXR_NS::UsdStagePtr& stage, const PXR_NS::SdfPath& under = {});

// What `prim` plays; nothing when it isn't a `SpatialAudio` or names no file. `range` is the
// playback range: gain that is animated is read at its whole frames, the first of
// playbackFrames() on, and its ends stand in for the stage's when those aren't both authored.
// Resolves the file's path, which waits for a server unless the caller holds an
// `assets::NoWait`.
std::optional<AudioTrack> audioTrack(const PXR_NS::UsdPrim& prim, const TimeRange& range);

}  // namespace usdcc::usd
