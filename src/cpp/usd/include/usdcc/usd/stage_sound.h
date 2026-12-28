#pragma once

// A stage's sound as a file (docs/in-progress/AUDIO.md §7.1), without an audio output: the same mix
// that plays, whatever the volume, the mute and the playback mode are.

#include "usdcc/core/export.h"

#include <pxr/base/gf/matrix4d.h>

#include <QString>

#include <optional>
#include <vector>

namespace usdcc::usd {

class HydraViewportWindow;
class Stage;

// From the world into the space of the camera that `window` looks through now: who listens there
// hears the stage's `spatial` sounds from their places (docs/in-progress/AUDIO.md §6). Nothing for
// a view without perspective, whose camera is nowhere in particular.
USDCC_USD_UI_API std::optional<PXR_NS::GfMatrix4d> listenerIn(const HydraViewportWindow& window);

// Whether the stage has a sound, one that can't be played too.
USDCC_USD_UI_API bool hasSound(const Stage& stage);

// Whether `file` is one of the files the stage plays, as far as is known without asking a server.
USDCC_USD_UI_API bool playsFile(const Stage& stage, const QString& file);

// Writes what the stage sounds like for `frames` frames from the time code `first` on, to a WAV
// file exactly as long as they are. Returns once it is written; the event loop runs
// meanwhile, without the user's input. A sound that can't be found or read is named in a
// toast and is missing in the file. False when it wrote none, with `error` set.
//
// `listeners` has listenerIn() for each frame. At a frame without one, the `spatial` sounds are
// the same on both sides.
USDCC_USD_UI_API bool writeStageSound(const Stage& stage, double first, int frames, const QString& file, QString* error = nullptr,
                                      const std::vector<std::optional<PXR_NS::GfMatrix4d>>& listeners = {});

}  // namespace usdcc::usd
