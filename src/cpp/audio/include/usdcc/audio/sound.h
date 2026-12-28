#pragma once

// Sound files, decoded whole into memory (docs/in-progress/AUDIO.md §4, §5.3).

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace usdcc::audio {

// Samples a second, of every sound and of what is mixed from them.
inline constexpr int kSampleRate = 48000;

// The longest file that is decoded: about 350 MB.
inline constexpr int kLongestMinutes = 30;

// The lowest and the highest sample of a stretch, left and right together.
struct Range16 {
    std::int16_t low = 0;
    std::int16_t high = 0;
};

// Frames in each of a sound's `peaks`.
inline constexpr std::int64_t kPeakFrames = 256;

// A whole file, as 48 kHz stereo.
struct Sound {
    std::vector<std::int16_t> samples;  // left, right, left, ...
    std::vector<Range16> peaks;         // of every kPeakFrames frames, as decode() fills it

    // Its length: a frame is a left and a right sample.
    std::int64_t frames() const { return static_cast<std::int64_t>(samples.size() / 2); }
};

// Decodes the bytes of a WAV, MP3 or FLAC file, on macOS and Windows of an M4A too. `extension`
// is a hint, as in "mp3": the bytes decide. Without a sound, `problem` is a sentence for the
// user that says why. A file that was cut short gives what is there. For any thread; a long
// file takes a while.
std::shared_ptr<const Sound> decode(std::span<const std::byte> file, std::string_view extension, std::string& problem);

// A mixed level as a file has it.
std::int16_t toFile(float level);

}  // namespace usdcc::audio
