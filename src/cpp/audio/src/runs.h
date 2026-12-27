#pragma once

// Which part of a track's file sounds when: what mix() and outline() have in common.

#include "usdcc/audio/mix.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace usdcc::audio {

// Farther than any playback gets, in samples (some 600 years), and far from overflowing.
inline constexpr std::int64_t kFar = 1'000'000'000'000'000;

// `samples` to the nearest whole one, inside -kFar..kFar. Not a number is -kFar.
inline std::int64_t wholeSamples(double samples) {
    constexpr auto limit = static_cast<double>(kFar);
    if (!(samples > -limit)) return -kFar;
    return samples < limit ? std::llround(samples) : kFar;
}

// The gain at `frame`, counted from the first of `gain`, which isn't empty.
inline float gainAt(const std::vector<float>& gain, double frame) {
    float value = gain.back();
    if (!(frame > 0.0)) {
        value = gain.front();
    } else if (frame < static_cast<double>(gain.size() - 1)) {
        const auto before = static_cast<std::size_t>(frame);
        const auto part = static_cast<float>(frame - static_cast<double>(before));
        value = gain[before] + (gain[before + 1] - gain[before]) * part;
    }
    return std::max(0.0f, value);
}

// Calls `run(sample, position, count)` for each stretch of the file that sounds from `from` to
// `to`: `count` samples from `position` in the file on, heard from `sample` on. The track
// begins at the sample `start` and is over at `end`.
template <typename Run>
void forEachRun(const Track& track, std::int64_t start, std::int64_t end, std::int64_t from, std::int64_t to, Run&& run) {
    const std::int64_t length = track.sound ? track.sound->frames() : 0;
    if (length == 0) return;
    const std::int64_t offset = std::max<std::int64_t>(0, wholeSamples(track.mediaOffset * kSampleRate));
    // The first run is what the offset leaves of the file. The later ones are all of it.
    const std::int64_t firstRun = std::max<std::int64_t>(0, length - offset);
    end = std::min(to, end);
    if (!track.loops) end = std::min(end, start + firstRun);

    for (std::int64_t sample = std::max(from, start); sample < end;) {
        const std::int64_t played = sample - start;
        const std::int64_t position = played < firstRun ? offset + played : (played - firstRun) % length;
        const std::int64_t count = std::min(end - sample, length - position);
        run(sample, position, count);
        sample += count;
    }
}

}  // namespace usdcc::audio
