#pragma once

#include <cstdint>
#include <vector>

namespace usdcc::audio {

// Stereo samples (left, right, left, ...) at `rate` a second, at kSampleRate. Sample n of the
// result is the sound at n / kSampleRate seconds: nothing moves, and the length is the same time.
//
// Not miniaudio's converter, which is made for a stream: it delays a 44.1 kHz file by 1.25
// samples and a 22.05 kHz one by 3.65, and takes a third off 15 kHz
// (docs/in-progress/AUDIO_IMPLEMENTATION.md §3.1). With the whole file at hand neither is needed.
std::vector<std::int16_t> resampled(std::vector<std::int16_t> stereo, std::int64_t rate);

}  // namespace usdcc::audio
