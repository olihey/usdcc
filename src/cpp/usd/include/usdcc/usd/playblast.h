#pragma once

// A viewport playblast (docs/done/ANIMATION.md phase 5): the viewport's picture at each frame of a
// range, written as an image sequence, or as one video (docs/done/VIDEO.md). Each frame is
// drawn at its time and grabbed once the renderer has converged (Storm at once, a path tracer when
// it's done), as grabRendered() has it: the scene with the grid and the selection outline, without
// the HUD. With a resolution a picture is the gate alone, at exactly that size
// (docs/done/VIEWPORT_CAMERA.md §4); without one it is the viewport, at its size on screen.

#include "usdcc/core/export.h"

#include "usdcc/usd/time_range.h"

#include <QString>
#include <QStringList>

#include <functional>
#include <vector>

namespace usdcc::usd {

class HydraViewportWindow;
class Stage;

struct PlayblastOptions {
    TimeRange frames{1.0, 1.0};
    double step = 1.0;
    // Where each frame goes, with its number: "<frame>", "####", "$F4" or "$F" (four digits),
    // else ".<frame>" before the extension. PNG, JPEG or TIFF, by the extension. With .mp4 it is
    // playblastVideoFile() that is written.
    QString pattern;
    // Also writes the stage's sound (stage_sound.h), as long as the frames written and heard from
    // the viewport's camera: into the video, or to playblastSoundFile(). Beside images there is
    // none with a step other than 1, which it wouldn't fit. A video shows each picture for as
    // long as its step.
    bool sound = false;
    // Longest per frame for a renderer to converge before the frame is taken as it is (ms).
    int convergeTimeoutMs = 30000;
};

// `pattern` with `frame`'s number in it, as PlayblastOptions::pattern says.
USDCC_USD_UI_API QString playblastFile(const QString& pattern, double frame);
// Whether `pattern` is a video's name, and the file: the name without a frame's number.
USDCC_USD_UI_API bool isPlayblastVideo(const QString& pattern);
USDCC_USD_UI_API QString playblastVideoFile(const QString& pattern);
// The sound's file beside those: `pattern` without the number, and .wav for the extension.
USDCC_USD_UI_API QString playblastSoundFile(const QString& pattern);
// Whether a playblast to `pattern` at this step can have the stage's sound.
USDCC_USD_UI_API bool soundFits(const QString& pattern, double step);
// The frames of the range, `step` apart, the last one included.
USDCC_USD_UI_API std::vector<double> playblastFrames(const PlayblastOptions& options);

// Plays the stage through `options.frames` in `window` and writes each picture. `progress`
// is told after each frame (frames done, frames in all) and stops it by returning false. The
// stage's time is put back afterwards. Returns the files written, the sound's last; on a failure,
// the ones written so far, with `error` set; of a video there is none then, and one that was there
// stays. It doesn't begin when it would replace a file that the stage plays.
USDCC_USD_UI_API QStringList playblast(HydraViewportWindow& window, Stage& stage, const PlayblastOptions& options,
                                       const std::function<bool(int done, int total)>& progress = {},
                                       QString* error = nullptr);

}  // namespace usdcc::usd
