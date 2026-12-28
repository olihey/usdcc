#include "usdcc/audio/wav.h"

#include "usdcc/audio/sound.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <vector>

namespace usdcc::audio {
namespace {

constexpr std::uint32_t kChannels = 2;
constexpr std::uint32_t kBytesPerFrame = kChannels * 2;
// Mixed at a time: a second.
constexpr std::int64_t kBlock = kSampleRate;

void put(std::vector<std::byte>& bytes, std::string_view text) {
    for (const char letter : text) bytes.push_back(static_cast<std::byte>(letter));
}

// The lowest byte first, whatever the computer has.
void put(std::vector<std::byte>& bytes, std::uint32_t value, int count) {
    for (int i = 0; i < count; ++i) bytes.push_back(static_cast<std::byte>(value >> (8 * i) & 0xffU));
}

}  // namespace

bool writeWav(std::span<const Track> tracks, const Timeline& timeline, std::int64_t samples,
              const std::function<bool(std::span<const std::byte>)>& write) {
    if (samples < 0 || samples > kMostWavSamples) return false;
    const std::uint32_t size = static_cast<std::uint32_t>(samples) * kBytesPerFrame;
    std::vector<std::byte> bytes;
    put(bytes, "RIFF");
    put(bytes, size + kWavHeader - 8, 4);
    put(bytes, "WAVEfmt ");
    put(bytes, 16, 4);
    put(bytes, 1, 2);  // plain samples
    put(bytes, kChannels, 2);
    put(bytes, kSampleRate, 4);
    put(bytes, kSampleRate * kBytesPerFrame, 4);
    put(bytes, kBytesPerFrame, 2);
    put(bytes, 16, 2);
    put(bytes, "data");
    put(bytes, size, 4);
    if (!write(bytes)) return false;

    std::vector<float> mixed;
    for (std::int64_t from = 0; from < samples; from += kBlock) {
        mixed.resize(static_cast<std::size_t>(std::min(kBlock, samples - from)) * kChannels);
        mix(tracks, timeline, from, mixed);
        bytes.clear();
        for (const float value : mixed) {
            const long level = std::clamp(std::lround(value * 32768.0f), -32768L, 32767L);
            put(bytes, static_cast<std::uint32_t>(level), 2);
        }
        if (!write(bytes)) return false;
    }
    return true;
}

}  // namespace usdcc::audio
