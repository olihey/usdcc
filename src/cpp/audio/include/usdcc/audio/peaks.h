#pragma once

// A sound to look at (docs/in-progress/AUDIO.md §3.3): how far it swings in each of a row of
// columns.

#include "usdcc/audio/mix.h"
#include "usdcc/audio/sound.h"

#include <span>
#include <vector>

namespace usdcc::audio {

// Sound::peaks for these samples.
std::vector<Range16> peaksOf(std::span<const std::int16_t> samples);

// How far down and up, -1 to 1. Both are 0 where nothing sounds.
struct Swing {
    float low = 0.0f;
    float high = 0.0f;
};

// The swing in each of `columns` equal parts of the time codes `from` to `to`, gains included.
// Of several tracks it is the widest, which isn't what they add up to. Fast enough for a
// repaint, however long the sounds are.
std::vector<Swing> outline(std::span<const Track> tracks, double timeCodesPerSecond, double from, double to, int columns);

}  // namespace usdcc::audio
