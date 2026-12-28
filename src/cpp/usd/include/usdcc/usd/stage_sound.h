#pragma once

// A stage's sound as a file (docs/in-progress/AUDIO.md §7.1), without an audio output: the same mix
// that plays, whatever the volume, the mute and the playback mode are.

#include "usdcc/core/export.h"

#include <pxr/base/gf/matrix4d.h>

#include "usdcc/usd/time_range.h"

#include <QString>

#include <cstdint>
#include <memory>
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

// The same sound a piece at a time, for a video, whose cameras aren't known until it is drawn.
// Making it reads the files, and waits and tells as writeStageSound() does.
class USDCC_USD_UI_API StageSound {
public:
    using Listener = std::optional<PXR_NS::GfMatrix4d>;

    StageSound(const Stage& stage, const TimeRange& frames);
    ~StageSound();
    StageSound(const StageSound&) = delete;
    StageSound& operator=(const StageSound&) = delete;

    // The `samples` from the sound's sample `first` on, left and right in turn: those between the
    // frames `begin` and `end`, heard by `atBegin` and, at the end, by `atEnd`.
    std::vector<std::int16_t> between(double begin, const Listener& atBegin, double end, const Listener& atEnd, std::int64_t first, std::int64_t samples) const;

private:
    friend bool writeStageSound(const Stage& stage, double first, int frames, const QString& file, QString* error,
                                const std::vector<std::optional<PXR_NS::GfMatrix4d>>& listeners);
    struct Data;
    std::unique_ptr<Data> m_data;
};

}  // namespace usdcc::usd
