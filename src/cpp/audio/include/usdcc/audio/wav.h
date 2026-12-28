#pragma once

// A mix as a file (docs/in-progress/AUDIO.md §7.1).

#include "usdcc/audio/mix.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <span>
#include <vector>

namespace usdcc::audio {

// The header's bytes before the samples, and the most samples its 32-bit sizes can say: 6 hours.
inline constexpr std::uint32_t kWavHeader = 44;
inline constexpr std::int64_t kMostWavSamples = (std::numeric_limits<std::uint32_t>::max() - kWavHeader) / 4;

// Gives `write` a WAV file piece by piece, 48 kHz stereo in 16 bits: `samples` samples of what
// mix() gives, from the start of the playback. False when `write` gave false, which ends it, or
// when it would be longer than kMostWavSamples. `places` has the tracks' places at each frame,
// between which they move evenly; without any the tracks are as they are.
bool writeWav(std::span<const Track> tracks, const Timeline& timeline, std::int64_t samples,
              const std::function<bool(std::span<const std::byte>)>& write, std::span<const std::vector<Place>> places = {});

}  // namespace usdcc::audio
