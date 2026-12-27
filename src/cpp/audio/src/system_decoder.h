#pragma once

// The operating system's own decoders, for what miniaudio doesn't read: MP4 files with AAC or
// Apple Lossless in them (docs/in-progress/AUDIO.md §4.1). decode_mac.cpp, decode_win.cpp and
// decode_none.cpp.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace usdcc::audio {

#if defined(__APPLE__) || defined(_WIN32)
inline constexpr bool kSystemDecodesM4a = true;
#else
inline constexpr bool kSystemDecodesM4a = false;
#endif

struct Decoded {
    std::vector<std::int16_t> samples;  // interleaved
    std::uint32_t channels = 0;
    std::uint32_t rate = 0;
};

// All of an MP4 file's sound, or somewhat more than `longestSeconds` of a longer one. The
// encoder's padding may still be in it. False when it can't be decoded: `problem` says why, if
// there is more to say than that. On Linux it always is.
bool decodeWithSystem(std::span<const std::byte> file, double longestSeconds, Decoded& decoded, std::string& problem);

}  // namespace usdcc::audio
